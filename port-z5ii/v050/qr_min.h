// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Clean-room pure-C ISO/IEC 18004 QR Code encoder (Versions 1..5, ECC-L / ECC-M,
 * Byte mode, 8-mask penalty evaluation) + horizontal RLE rectangle emitter for
 * OpenVG vector rendering (0 B heap / 0 B Pool 0 bitmap allocation).
 */
#ifndef QR_MIN_H
#define QR_MIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QR_MIN_MAX_VER   5u
#define QR_MIN_MAX_SIZE  37u   /* Version 5 = 4*5 + 17 = 37 modules per side */
#define QR_MIN_MAX_BYTES 172u  /* ceil(37*37 / 8) */
#define QR_MIN_MAX_RECTS 420u  /* Worst-case RLE horizontal runs for V1..V5 */

enum qr_min_ecc {
    QR_ECC_L = 0,
    QR_ECC_M = 1
};

typedef struct {
    uint8_t version;                  /* 1..5 */
    uint8_t size;                     /* 21, 25, 29, 33, or 37 */
    uint8_t ecc;                      /* QR_ECC_L or QR_ECC_M */
    uint8_t mask;                     /* chosen mask 0..7 */
    uint8_t bits[QR_MIN_MAX_BYTES];   /* row-major bitset: 1 = dark, 0 = light */
} QrMinMatrix;

typedef struct {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} QrMinRect;

/* Query module at (x, y); returns true if dark, false if light or out-of-bounds. */
static inline bool qr_min_get(const QrMinMatrix *m, int x, int y) {
    if (!m || x < 0 || y < 0 || x >= (int)m->size || y >= (int)m->size) return false;
    unsigned idx = (unsigned)y * (unsigned)m->size + (unsigned)x;
    return ((m->bits[idx >> 3] >> (idx & 7u)) & 1u) != 0u;
}

/* Encode arbitrary byte payload into smallest fitting QR Version 1..5 at given ECC.
 * Returns true on success, false if len == 0 or exceeds V5 capacity (106 B for L, 84 B for M).
 */
bool qr_min_encode(const uint8_t *data, size_t len, uint8_t ecc, QrMinMatrix *out);

/* Convenience wrapper for NUL-terminated UTF-8 / ASCII text (e.g. WIFI:... or http://...). */
bool qr_min_encode_text(const char *text, uint8_t ecc, QrMinMatrix *out);

/* Horizontal RLE merge of dark modules into integer-pixel rectangles inside a box
 * of size box_size x box_size anchored at (box_x, box_y) with >= 4-module white quiet zone.
 * Writes quiet-zone outer box coords to *out_qz (optional) and dark module rects to rects[0..cap-1].
 * Returns number of dark rects emitted, or 0 on overflow/error.
 */
unsigned qr_min_rle_rects(const QrMinMatrix *m,
                          int16_t box_x, int16_t box_y, int16_t box_size,
                          QrMinRect *rects, unsigned cap,
                          int16_t *out_scale, QrMinRect *out_qz);

/* Tight-border variant for FPW Atelier Darkroom QR modal: emits an exact >=quiet_mods
 * (2.0-module, 12-16 px) matte light border snugly hugging the dark QR modules with
 * zero bloated white slab padding around the quiet zone!
 */
unsigned qr_min_rle_rects_tight(const QrMinMatrix *m,
                                int16_t box_x, int16_t box_y, int16_t box_size,
                                int16_t quiet_mods,
                                QrMinRect *rects, unsigned cap,
                                int16_t *out_scale, QrMinRect *out_qz);

#endif /* QR_MIN_H */
