// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Clean-room pure-C ISO/IEC 18004 QR Code encoder (Versions 1..5, ECC-L & ECC-M).
 * Freestanding C11: zero libc heap allocation, zero external dependencies.
 * Every Reed-Solomon generator, alignment coordinate, format BCH(15,5) bitstring,
 * and 8-mask penalty rule is implemented directly from ISO/IEC 18004:2015 tables.
 */
#include "qr_min.h"

/* GF(2^8) multiplication modulo primitive polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11D). */
static uint8_t qr_gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1u) r ^= a;
        uint8_t hi = (uint8_t)(a & 0x80u);
        a = (uint8_t)(a << 1);
        if (hi) a ^= 0x1Du;
        b >>= 1;
    }
    return r;
}

/* Compute Reed-Solomon remainder of data[0..dlen-1] over generator degree ec_len (<= 26). */
static void qr_rs_compute(const uint8_t *data, unsigned dlen, uint8_t *ec_out, unsigned ec_len) {
    uint8_t gen[27];
    for (unsigned i = 0; i <= ec_len; i++) gen[i] = 0;
    gen[0] = 1;
    uint8_t root = 1;
    for (unsigned i = 0; i < ec_len; i++) {
        for (unsigned j = i + 1u; j > 0; j--) {
            gen[j] = (uint8_t)(gen[j] ^ qr_gf_mul(gen[j - 1u], root));
        }
        root = qr_gf_mul(root, 2u);
    }
    for (unsigned i = 0; i < ec_len; i++) ec_out[i] = 0;
    for (unsigned i = 0; i < dlen; i++) {
        uint8_t factor = (uint8_t)(data[i] ^ ec_out[0]);
        for (unsigned j = 0; j + 1u < ec_len; j++) ec_out[j] = ec_out[j + 1u];
        ec_out[ec_len - 1u] = 0;
        for (unsigned j = 0; j < ec_len; j++) {
            ec_out[j] = (uint8_t)(ec_out[j] ^ qr_gf_mul(gen[j + 1u], factor));
        }
    }
}

/* ISO/IEC 18004 Table 9 parameters for Versions 1..5, ECC-L (0) and ECC-M (1). */
typedef struct {
    uint8_t data_cw;   /* total data codewords */
    uint8_t ec_per_bk; /* EC codewords per block */
    uint8_t blocks;    /* number of RS blocks (1 or 2; all equal size for V1..V5 L/M) */
} QrVerSpec;

static const QrVerSpec QR_SPECS[5][2] = {
    /* V1 (21x21, 26 cw)  */ { { 19,  7, 1 }, { 16, 10, 1 } },
    /* V2 (25x25, 44 cw)  */ { { 34, 10, 1 }, { 28, 16, 1 } },
    /* V3 (29x29, 70 cw)  */ { { 55, 15, 1 }, { 44, 26, 1 } },
    /* V4 (33x33, 100 cw) */ { { 80, 20, 1 }, { 64, 18, 2 } },
    /* V5 (37x37, 134 cw) */ { {108, 26, 1 }, { 86, 24, 2 } },
};

/* Alignment pattern center coordinate for V2..V5 (V1 has none). */
static const uint8_t QR_ALIGN_POS[5] = { 0, 18, 22, 26, 30 };

/* ISO/IEC 18004 Annex C: 15-bit BCH(15,5) format info XOR 0x5412.
 * ecc_bits: L = 01 (1), M = 00 (0).
 */
static uint16_t qr_format_bits(uint8_t ecc, uint8_t mask) {
    unsigned data = (((ecc == QR_ECC_L) ? 1u : 0u) << 3) | ((unsigned)mask & 7u);
    unsigned rem = data << 10;
    for (int i = 14; i >= 10; i--) {
        if (rem & (1u << i)) rem ^= (0x537u << (i - 10));
    }
    return (uint16_t)(((data << 10) | rem) ^ 0x5412u);
}

static inline void set_mod(uint8_t grid[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE],
                           uint8_t func[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE],
                           int size, int x, int y, uint8_t dark) {
    if (x < 0 || y < 0 || x >= size || y >= size) return;
    grid[y][x] = dark ? 1u : 0u;
    func[y][x] = 1u;
}

static void draw_finder(uint8_t grid[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE],
                        uint8_t func[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE],
                        int size, int cx, int cy) {
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            int ax = dx < 0 ? -dx : dx;
            int ay = dy < 0 ? -dy : dy;
            int d = ax > ay ? ax : ay;
            uint8_t dark = (d != 2 && d != 4) ? 1u : 0u;
            set_mod(grid, func, size, cx + dx, cy + dy, dark);
        }
    }
}

static void draw_alignment(uint8_t grid[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE],
                           uint8_t func[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE],
                           int size, int cx, int cy) {
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            int ax = dx < 0 ? -dx : dx;
            int ay = dy < 0 ? -dy : dy;
            int d = ax > ay ? ax : ay;
            set_mod(grid, func, size, cx + dx, cy + dy, (d != 1) ? 1u : 0u);
        }
    }
}

static void draw_format(uint8_t grid[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE],
                        uint8_t func[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE],
                        int size, uint16_t bits) {
    /* Copy 1 around top-left finder: bit 0 at (8,0) .. bit 14 at (0,8) */
    for (int i = 0; i <= 5; i++) set_mod(grid, func, size, 8, i, (uint8_t)((bits >> i) & 1u));
    set_mod(grid, func, size, 8, 7, (uint8_t)((bits >> 6) & 1u));
    set_mod(grid, func, size, 8, 8, (uint8_t)((bits >> 7) & 1u));
    set_mod(grid, func, size, 7, 8, (uint8_t)((bits >> 8) & 1u));
    for (int i = 9; i < 15; i++) set_mod(grid, func, size, 14 - i, 8, (uint8_t)((bits >> i) & 1u));

    /* Copy 2 split across top-right and bottom-left finders */
    for (int i = 0; i < 8; i++) set_mod(grid, func, size, size - 1 - i, 8, (uint8_t)((bits >> i) & 1u));
    for (int i = 8; i < 15; i++) set_mod(grid, func, size, 8, size - 15 + i, (uint8_t)((bits >> i) & 1u));
    /* Dark module (always 1) at (8, size - 8) */
    set_mod(grid, func, size, 8, size - 8, 1u);
}

static bool mask_cond(uint8_t mask, int x, int y) {
    switch (mask) {
        case 0: return ((x + y) % 2) == 0;
        case 1: return (y % 2) == 0;
        case 2: return (x % 3) == 0;
        case 3: return ((x + y) % 3) == 0;
        case 4: return (((y / 2) + (x / 3)) % 2) == 0;
        case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
        case 6: return ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0;
        case 7: return ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0;
        default: return false;
    }
}

/* ISO/IEC 18004 §7.8.3.1 penalty score (N1 + N2 + N3 + N4). */
static uint32_t qr_penalty(const uint8_t g[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE], int size) {
    uint32_t pen = 0;

    /* N1: adjacent same-color modules in row/col (>= 5 -> 3 + run - 5) */
    for (int y = 0; y < size; y++) {
        uint8_t cur = g[y][0];
        int run = 1;
        for (int x = 1; x < size; x++) {
            if (g[y][x] == cur) {
                run++;
            } else {
                if (run >= 5) pen += (uint32_t)(3 + (run - 5));
                cur = g[y][x];
                run = 1;
            }
        }
        if (run >= 5) pen += (uint32_t)(3 + (run - 5));
    }
    for (int x = 0; x < size; x++) {
        uint8_t cur = g[0][x];
        int run = 1;
        for (int y = 1; y < size; y++) {
            if (g[y][x] == cur) {
                run++;
            } else {
                if (run >= 5) pen += (uint32_t)(3 + (run - 5));
                cur = g[y][x];
                run = 1;
            }
        }
        if (run >= 5) pen += (uint32_t)(3 + (run - 5));
    }

    /* N2: 2x2 same-color blocks (+3 each) */
    for (int y = 0; y + 1 < size; y++) {
        for (int x = 0; x + 1 < size; x++) {
            uint8_t v = g[y][x];
            if (v == g[y][x + 1] && v == g[y + 1][x] && v == g[y + 1][x + 1]) pen += 3u;
        }
    }

    /* N3: finder-like 1:1:3:1:1 with 4 light modules on either side (+40 each) */
    static const uint8_t p1[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
    static const uint8_t p2[11] = {0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1};
    for (int y = 0; y < size; y++) {
        for (int x = 0; x + 11 <= size; x++) {
            bool m1 = true, m2 = true;
            for (int k = 0; k < 11; k++) {
                if (g[y][x + k] != p1[k]) m1 = false;
                if (g[y][x + k] != p2[k]) m2 = false;
            }
            if (m1) pen += 40u;
            if (m2) pen += 40u;
        }
    }
    for (int x = 0; x < size; x++) {
        for (int y = 0; y + 11 <= size; y++) {
            bool m1 = true, m2 = true;
            for (int k = 0; k < 11; k++) {
                if (g[y + k][x] != p1[k]) m1 = false;
                if (g[y + k][x] != p2[k]) m2 = false;
            }
            if (m1) pen += 40u;
            if (m2) pen += 40u;
        }
    }

    /* N4: dark/total ratio deviation from 50% in 5% steps (+10 per step) */
    int dark = 0;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++)
            if (g[y][x]) dark++;
    int total = size * size;
    int pct = (dark * 100) / total;
    int diff = pct > 50 ? pct - 50 : 50 - pct;
    pen += (uint32_t)((diff / 5) * 10);
    return pen;
}

/* R246 H-1: Static single-writer BSS workspace (~5.5 KiB) owned exclusively by
 * wd_worker_task, keeping qr_min_encode() stack frame well under 1 KiB! */
#ifndef Z5_V060
static uint8_t qr_ws_base[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE];
static uint8_t qr_ws_func[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE];
static uint8_t qr_ws_cand[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE];
static uint8_t qr_ws_best[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE];

#endif
bool qr_min_encode(const uint8_t *data, size_t len, uint8_t ecc, QrMinMatrix *out) {
#ifdef Z5_V060
    typedef uint8_t Plane[QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE];
    extern void *v060_qr_workspace(void);
    Plane *planes=v060_qr_workspace();
    if (!planes) return false;
    #define qr_ws_base planes[0]
    #define qr_ws_func planes[1]
    #define qr_ws_cand planes[2]
    #define qr_ws_best planes[3]
#endif
    if (!data || !out || len == 0 || ecc > QR_ECC_M) return false;

    /* Select smallest version 1..5 whose byte-mode capacity >= len.
     * Byte mode overhead for V1..V9: 4-bit mode (0100) + 8-bit count + 4-bit terminator = 2 bytes.
     */
    unsigned ver = 0;
    for (unsigned v = 1; v <= QR_MIN_MAX_VER; v++) {
        unsigned cap = (unsigned)QR_SPECS[v - 1u][ecc].data_cw - 2u;
        if (len <= cap) { ver = v; break; }
    }
    if (ver == 0) return false;

    const QrVerSpec spec = QR_SPECS[ver - 1u][ecc];
    const unsigned data_cw = spec.data_cw;
    const unsigned ec_cw = spec.ec_per_bk;
    const unsigned blocks = spec.blocks;
    const unsigned total_cw = data_cw + ec_cw * blocks;

    /* Build byte-mode data codewords: [0100][len:8][data bytes][0000][pad 0xEC/0x11...] */
    uint8_t dcw[112];
    for (unsigned i = 0; i < sizeof(dcw); i++) dcw[i] = 0;
    dcw[0] = (uint8_t)(0x40u | ((len >> 4) & 0x0Fu));
    dcw[1] = (uint8_t)((len << 4) & 0xF0u);
    for (size_t i = 0; i < len; i++) {
        dcw[i + 1u] |= (uint8_t)(data[i] >> 4);
        dcw[i + 2u] = (uint8_t)(((unsigned)data[i] << 4) & 0xF0u);
    }
    /* Terminator 0000 is already in low nibble of dcw[len + 1]. Pad remaining bytes. */
    for (unsigned i = (unsigned)len + 2u; i < data_cw; i++) {
        dcw[i] = ((i - ((unsigned)len + 2u)) & 1u) ? 0x11u : 0xECu;
    }

    /* Split into RS blocks (1 or 2 equal-size blocks for all V1..V5 L/M) and interleave. */
    uint8_t ec_blk[2][26];
    const unsigned b_dlen = data_cw / blocks;
    for (unsigned b = 0; b < blocks; b++) {
        qr_rs_compute(dcw + b * b_dlen, b_dlen, ec_blk[b], ec_cw);
    }

    uint8_t final_cw[140];
    unsigned pos = 0;
    for (unsigned i = 0; i < b_dlen; i++) {
        for (unsigned b = 0; b < blocks; b++) {
            final_cw[pos++] = dcw[b * b_dlen + i];
        }
    }
    for (unsigned i = 0; i < ec_cw; i++) {
        for (unsigned b = 0; b < blocks; b++) {
            final_cw[pos++] = ec_blk[b][i];
        }
    }

    const int size = (int)(17u + 4u * ver);
    for (unsigned y = 0; y < QR_MIN_MAX_SIZE; y++) {
        for (unsigned x = 0; x < QR_MIN_MAX_SIZE; x++) {
            qr_ws_base[y][x] = 0;
            qr_ws_func[y][x] = 0;
        }
    }

    /* Timing patterns */
    for (int i = 0; i < size; i++) {
        set_mod(qr_ws_base, qr_ws_func, size, i, 6, (uint8_t)((i & 1) == 0));
        set_mod(qr_ws_base, qr_ws_func, size, 6, i, (uint8_t)((i & 1) == 0));
    }
    /* Three finder patterns + white separators */
    draw_finder(qr_ws_base, qr_ws_func, size, 3, 3);
    draw_finder(qr_ws_base, qr_ws_func, size, size - 4, 3);
    draw_finder(qr_ws_base, qr_ws_func, size, 3, size - 4);
    /* Alignment pattern (V2..V5) */
    if (ver >= 2u) {
        int a = (int)QR_ALIGN_POS[ver - 1u];
        draw_alignment(qr_ws_base, qr_ws_func, size, a, a);
    }
    /* Reserve format info modules with dummy bits (overwritten per mask) */
    draw_format(qr_ws_base, qr_ws_func, size, 0);

    /* Zig-zag data codeword placement */
    unsigned bit_idx = 0;
    const unsigned total_bits = total_cw * 8u;
    int upward = 1;
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int step = 0; step < size; step++) {
            int y = upward ? (size - 1 - step) : step;
            for (int dx = 0; dx < 2; dx++) {
                int x = right - dx;
                if (qr_ws_func[y][x]) continue;
                uint8_t bit = 0;
                if (bit_idx < total_bits) {
                    bit = (uint8_t)((final_cw[bit_idx >> 3] >> (7u - (bit_idx & 7u))) & 1u);
                }
                qr_ws_base[y][x] = bit;
                bit_idx++;
            }
        }
        upward = !upward;
    }

    /* Evaluate all 8 masks and pick the minimum ISO/IEC 18004 penalty mask */
    uint8_t best_mask = 0;
    uint32_t best_pen = 0xFFFFFFFFu;

    for (uint8_t m = 0; m < 8u; m++) {
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                uint8_t v = qr_ws_base[y][x];
                if (!qr_ws_func[y][x] && mask_cond(m, x, y)) v ^= 1u;
                qr_ws_cand[y][x] = v;
            }
        }
        draw_format(qr_ws_cand, qr_ws_func, size, qr_format_bits(ecc, m));
        uint32_t pen = qr_penalty(qr_ws_cand, size);
        if (pen < best_pen) {
            best_pen = pen;
            best_mask = m;
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++)
                    qr_ws_best[y][x] = qr_ws_cand[y][x];
        }
    }

    /* Pack bitmatrix into output struct */
    out->version = (uint8_t)ver;
    out->size = (uint8_t)size;
    out->ecc = ecc;
    out->mask = best_mask;
    for (unsigned i = 0; i < QR_MIN_MAX_BYTES; i++) out->bits[i] = 0;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (qr_ws_best[y][x]) {
                unsigned idx = (unsigned)y * (unsigned)size + (unsigned)x;
                out->bits[idx >> 3] |= (uint8_t)(1u << (idx & 7u));
            }
        }
    }
    return true;
}

bool qr_min_encode_text(const char *text, uint8_t ecc, QrMinMatrix *out) {
    if (!text) return false;
    size_t len = 0;
    while (text[len] && len < 120u) len++;
    return qr_min_encode((const uint8_t *)text, len, ecc, out);
}

unsigned qr_min_rle_rects(const QrMinMatrix *m,
                          int16_t box_x, int16_t box_y, int16_t box_size,
                          QrMinRect *rects, unsigned cap,
                          int16_t *out_scale, QrMinRect *out_qz) {
    if (!m || !rects || m->size < 21u || m->size > QR_MIN_MAX_SIZE) return 0;
    const int total_mods = (int)m->size + 8; /* 4-module quiet zone on every side */
    if (box_size < total_mods) return 0;
    const int scale = (int)box_size / total_mods;
    if (scale < 1) return 0;
    const int drawn = total_mods * scale;
    const int pad = ((int)box_size - drawn) / 2;
    const int qz_x = (int)box_x + pad;
    const int qz_y = (int)box_y + pad;
    const int qr_x0 = qz_x + 4 * scale;
    const int qr_y0 = qz_y + 4 * scale;

    if (out_scale) *out_scale = (int16_t)scale;
    if (out_qz) {
        out_qz->x = (int16_t)box_x;
        out_qz->y = (int16_t)box_y;
        out_qz->w = box_size;
        out_qz->h = box_size;
    }

    unsigned n = 0;
    for (int y = 0; y < (int)m->size; y++) {
        int x = 0;
        while (x < (int)m->size) {
            if (!qr_min_get(m, x, y)) { x++; continue; }
            int x0 = x;
            while (x < (int)m->size && qr_min_get(m, x, y)) x++;
            if (n >= cap) return 0;
            rects[n].x = (int16_t)(qr_x0 + x0 * scale);
            rects[n].y = (int16_t)(qr_y0 + y * scale);
            rects[n].w = (int16_t)((x - x0) * scale);
            rects[n].h = (int16_t)scale;
            n++;
        }
    }
    return n;
}

unsigned qr_min_rle_rects_tight(const QrMinMatrix *m,
                                int16_t box_x, int16_t box_y, int16_t box_size,
                                int16_t quiet_mods,
                                QrMinRect *rects, unsigned cap,
                                int16_t *out_scale, QrMinRect *out_qz) {
    if (!m || !rects || m->size < 21u || m->size > QR_MIN_MAX_SIZE) return 0;
    if (quiet_mods < 2) quiet_mods = 2; /* R267 M-3: strictly enforce >= 2.0-module quiet zone! */
    if (quiet_mods > 4) quiet_mods = 4;
    const int total_mods = (int)m->size + 2 * (int)quiet_mods;
    if (box_size < total_mods) return 0;
    int scale = (int)box_size / total_mods;
    if (scale < 1) return 0;
    /* Cap pitch softly at 8 px so V1/V2 codes keep a sleek 16 px (exact 2.0-mod) border */
    if (scale > 8) scale = 8;
    const int qpx = (int)quiet_mods * scale; /* EXACT 2.0 modules on all 4 sides (12..16 px)! */
    const int dark_sz = (int)m->size * scale;
    const int mat_sz = dark_sz + 2 * qpx;
    if (mat_sz > (int)box_size) return 0;
    const int mat_x = (int)box_x + ((int)box_size - mat_sz) / 2;
    const int mat_y = (int)box_y + ((int)box_size - mat_sz) / 2;
    const int qr_x0 = mat_x + qpx;
    const int qr_y0 = mat_y + qpx;

    if (out_scale) *out_scale = (int16_t)scale;
    if (out_qz) {
        out_qz->x = (int16_t)mat_x;
        out_qz->y = (int16_t)mat_y;
        out_qz->w = (int16_t)mat_sz;
        out_qz->h = (int16_t)mat_sz;
    }

    unsigned n = 0;
    for (int y = 0; y < (int)m->size; y++) {
        int x = 0;
        while (x < (int)m->size) {
            if (!qr_min_get(m, x, y)) { x++; continue; }
            int x0 = x;
            while (x < (int)m->size && qr_min_get(m, x, y)) x++;
            if (n >= cap) return 0;
            rects[n].x = (int16_t)(qr_x0 + x0 * scale);
            rects[n].y = (int16_t)(qr_y0 + y * scale);
            rects[n].w = (int16_t)((x - x0) * scale);
            rects[n].h = (int16_t)scale;
            n++;
        }
    }
    return n;
}
