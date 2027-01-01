/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef EMULORA15_MIPU_H
#define EMULORA15_MIPU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Wire-compatible with Z5II C 1.20 2A51 body (397 x u16 = 794 bytes).
 * SD file format adds a 12-byte header: magic "2A51", body_size=794, crc32. */
enum {
    EM15_TABLE_WORDS = 397u,
    EM15_TABLE_BYTES = 794u,
    EM15_FILE_BYTES  = 806u,
    EM15_SECTORS     = 32u,
    EM15_RGB_KNOTS   = 65u,
    EM15_M1_LANES    = 9u,
    EM15_H_LANES     = 6u,
    EM15_RGB_LANES   = 3u,
    EM15_MAX_CODE12  = 4095u,
    EM15_DUAL_SLOTS  = 16u,   /* M1 + Set0 H[0..5] + Set1 H[0..5] + RGB[0..2] */
    EM15_CTRL_BW     = 0x0001u
};

typedef struct {
    uint16_t control;
    uint16_t matrix[EM15_M1_LANES];
    uint16_t h[EM15_H_LANES][EM15_SECTORS];
    uint16_t rgb[EM15_RGB_LANES][EM15_RGB_KNOTS];
} Em15Table;

typedef struct {
    uint16_t strength_pct;   /* 0..100 (0 = exact byte-for-byte native bypass) */
    uint8_t  tone;           /* 0=neutral, 1=soft fade toe, 2=soft low contrast, 3=S-punch */
    int8_t   warmth;         /* -2..+2 */
    uint16_t light_less_q10; /* 0..1024 highlight roll-off strength above knee 2867 */
    uint8_t  zero_chroma;    /* 1 = force H[0..3]=0 and luma-matched R=G=B (when pct==100) */
    uint8_t  use_pchip;      /* 1 = Fritsch-Carlson cubic Hermite eval; 0 = linear eval */
} Em15SynthOpts;

/* Exact Z5II C 1.20 descriptor offsets inside job structure Y (verified from Z5II C 1.20 NOR image
 * 0x40E4FE50 & 0x40CA2974).
 *   Set 0 (even flags 0,2,4,6,8,10) -> HW 0x3000,0x3080,0x3100,0x3180,0x3200,0x3280.
 *   Set 1 (odd flags  1,3,5,7,9,11) -> HW 0x3040,0x30c0,0x3140,0x31c0,0x3240,0x32c0. */
extern const uint16_t em15_dual_y_offsets[EM15_DUAL_SLOTS];
extern const uint8_t  em15_dual_lane_bytes[EM15_DUAL_SLOTS];

extern const uint8_t  em15_axis_order[EM15_SECTORS];
extern const int32_t  em15_axis_edge[EM15_SECTORS + 1u];

int em15_validate_table(const Em15Table *t);
int em15_is_zero_chroma_table(const Em15Table *film);
void em15_pav_monotone_rgb65(const int32_t in[EM15_RGB_KNOTS],
                             uint16_t out[EM15_RGB_KNOTS],
                             int strict,
                             int anchor_ends);
int32_t em15_pchip_eval_rgb65(const uint16_t row[EM15_RGB_KNOTS], uint32_t x);
int32_t em15_linear_eval_rgb65(const uint16_t row[EM15_RGB_KNOTS], uint32_t x);
int32_t em15_light_less_q10(int32_t v, int32_t rolloff_q10);
void em15_cpxs_compose(Em15Table *out,
                       const Em15Table *native,
                       const Em15Table *film,
                       int pct,
                       int zero_chroma);
void em15_synth(Em15Table *out,
                const Em15Table *native,
                const Em15Table *film,
                const Em15SynthOpts *opts);
void em15_publish_dual(uintptr_t y_base, const Em15Table *dst, int matrix_override);
uint32_t em15_crc32(const uint8_t *data, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* EMULORA15_MIPU_H */
