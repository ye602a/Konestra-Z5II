/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef Z5II_WAV_STREAM_H
#define Z5II_WAV_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define Z5II_WAV_BUF_BYTES     2048u
#define Z5II_WAV_SAMPLE_RATE   48000u
#define Z5II_WAV_MIN_FRAMES    12000u   /* 250 ms @ 48 kHz */
#define Z5II_WAV_MAX_FRAMES    33600u   /* 700 ms @ 48 kHz */
#define Z5II_WAV_FADE_FRAMES   48u      /* 1 ms linear fade-in/out @ 48 kHz */
#define Z5II_WAV_MAX_CHUNKS    16u

/* 1st-order HPF @ fc=250 Hz, fs=48000 Hz: alpha_q15 = 31729 (-3 dB = 250.14 Hz). */
#define Z5II_HPF_ALPHA_Q15     31729

/* Soft limiter ceiling: -6.02 dBFS = 16384; knee = 12288 (-8.52 dBFS). */
#define Z5II_LIM_CEIL          16384
#define Z5II_LIM_KNEE          12288
#define Z5II_LIM_HEADROOM      (Z5II_LIM_CEIL - Z5II_LIM_KNEE)

/* PF-04 recommended RMS limit (-16 dBFS -> 5193). */
#define Z5II_PF04_MAX_RMS_AMP  5193u

typedef enum {
    Z5II_WAV_OK             = 0,
    Z5II_WAV_EOF            = 1,
    Z5II_WAV_ERR_ARG        = -1,
    Z5II_WAV_ERR_FORMAT     = -2,
    Z5II_WAV_ERR_IO         = -3,
    Z5II_WAV_ERR_DURATION   = -4,
    Z5II_WAV_ERR_CRC        = -5
} Z5iiWavStatus;

typedef struct {
    void *ctx;
    int (*read_at)(void *ctx, uint64_t pos, uint8_t *dst, uint32_t len, uint32_t *out_got);
} Z5iiWavSource;

typedef struct {
    uint16_t channels;
    uint16_t bits_per_sample;
    uint32_t sample_rate;
    uint32_t total_frames;
    uint32_t data_offset;
    uint32_t data_bytes;
    uint32_t file_size;
} Z5iiWavInfo;

typedef struct {
    Z5iiWavInfo info;
    uint32_t    frames_done;
    uint32_t    file_pos;
    uint32_t    buf_off;
    uint32_t    buf_len;
    int32_t     hpf_x_prev[2];
    int32_t     hpf_y_prev[2];
    uint32_t    peak_abs;
    uint64_t    sum_sq;
    uint64_t    sample_count;
    bool        hpf_enable;
    bool        limiter_enable;
    bool        open;
    uint8_t     buf[Z5II_WAV_BUF_BYTES];
} Z5iiWavStream;

int32_t z5ii_hpf250_step(int32_t x, int32_t *x_prev, int32_t *y_prev);
int32_t z5ii_soft_limit_m6db(int32_t x);

Z5iiWavStatus z5ii_wav_open(Z5iiWavStream *s,
                            const Z5iiWavSource *src,
                            uint32_t file_size,
                            bool verify_crc,
                            uint32_t expected_crc,
                            bool hpf_enable,
                            bool limiter_enable);

Z5iiWavStatus z5ii_wav_read_frames(Z5iiWavStream *s,
                                   const Z5iiWavSource *src,
                                   int16_t *out_stereo_pcm,
                                   uint32_t max_frames,
                                   uint32_t *out_frames);

uint32_t z5ii_wav_rms_amp(const Z5iiWavStream *s);

#endif /* Z5II_WAV_STREAM_H */
