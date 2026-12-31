/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "z5ii_wav_stream.h"

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t crc32_step(uint32_t crc, const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        crc ^= (uint32_t)p[i];
        for (unsigned b = 0; b < 8u; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (UINT32_C(0xEDB88320) & mask);
        }
    }
    return crc;
}

static uint32_t isqrt_u64(uint64_t x) {
    uint64_t op = x, res = 0u, one = UINT64_C(1) << 62;
    while (one > op) one >>= 2;
    while (one != 0u) {
        if (op >= res + one) { op -= res + one; res = (res >> 1) + one; }
        else res >>= 1;
        one >>= 2;
    }
    return (uint32_t)(res > UINT32_MAX ? UINT32_MAX : res);
}

int32_t z5ii_hpf250_step(int32_t x, int32_t *x_prev, int32_t *y_prev) {
    int64_t diff = (int64_t)*y_prev + (int64_t)x - (int64_t)*x_prev;
    int64_t prod = (int64_t)Z5II_HPF_ALPHA_Q15 * diff;
    int64_t y = (prod >= 0) ? ((prod + 16384) / 32768) : -((-prod + 16384) / 32768);
    if (y > 65535) y = 65535;
    else if (y < -65535) y = -65535;
    *x_prev = x;
    *y_prev = (int32_t)y;
    return (int32_t)y;
}

int32_t z5ii_soft_limit_m6db(int32_t x) {
    bool neg = (x < 0);
    int64_t ax = neg ? -(int64_t)x : (int64_t)x;
    int64_t ay = ax;
    if (ax > Z5II_LIM_KNEE) {
        int64_t excess = ax - Z5II_LIM_KNEE;
        ay = Z5II_LIM_KNEE + ((int64_t)Z5II_LIM_HEADROOM * excess) /
                             ((int64_t)Z5II_LIM_HEADROOM + excess);
        if (ay > Z5II_LIM_CEIL) ay = Z5II_LIM_CEIL;
    }
    return neg ? -(int32_t)ay : (int32_t)ay;
}

static bool read_exact(const Z5iiWavSource *src, uint64_t pos, uint8_t *dst, uint32_t n) {
    uint32_t done = 0u;
    while (done < n) {
        uint32_t got = 0u;
        if (src->read_at(src->ctx, pos + done, dst + done, n - done, &got) != 0 ||
            got == 0u || got > (n - done)) return false;
        done += got;
    }
    return true;
}

Z5iiWavStatus z5ii_wav_open(Z5iiWavStream *s,
                            const Z5iiWavSource *src,
                            uint32_t file_size,
                            bool verify_crc,
                            uint32_t expected_crc,
                            bool hpf_enable,
                            bool limiter_enable) {
    if (!s || !src || !src->read_at) return Z5II_WAV_ERR_ARG;
    for (size_t i = 0; i < sizeof(*s); i++) ((uint8_t *)s)[i] = 0u;
    if (file_size < 44u || file_size > 4u * 1024u * 1024u) return Z5II_WAV_ERR_FORMAT;

    if (verify_crc) {
        uint32_t crc = UINT32_C(0xFFFFFFFF), pos = 0u;
        while (pos < file_size) {
            uint32_t want = file_size - pos;
            if (want > Z5II_WAV_BUF_BYTES) want = Z5II_WAV_BUF_BYTES;
            if (!read_exact(src, pos, s->buf, want)) return Z5II_WAV_ERR_IO;
            crc = crc32_step(crc, s->buf, want);
            pos += want;
        }
        if (~crc != expected_crc) return Z5II_WAV_ERR_CRC;
    }

    uint8_t hdr[12];
    if (!read_exact(src, 0u, hdr, 12u)) return Z5II_WAV_ERR_IO;
    if (rd_le32(hdr + 0u) != UINT32_C(0x46464952) ||
        rd_le32(hdr + 8u) != UINT32_C(0x45564157) ||
        rd_le32(hdr + 4u) != file_size - 8u) return Z5II_WAV_ERR_FORMAT;

    bool got_fmt = false, got_data = false;
    uint32_t pos = 12u, rate = 0u, data_off = 0u, data_len = 0u;
    uint16_t channels = 0u, bps = 0u;

    for (unsigned ci = 0; ci < Z5II_WAV_MAX_CHUNKS && pos + 8u <= file_size; ci++) {
        uint8_t ch[8];
        if (!read_exact(src, pos, ch, 8u)) return Z5II_WAV_ERR_IO;
        uint32_t cid = rd_le32(ch + 0u), csz = rd_le32(ch + 4u);
        uint32_t payload_pos = pos + 8u, padded = csz + (csz & 1u);
        if (csz > file_size - payload_pos || padded > file_size - payload_pos)
            return Z5II_WAV_ERR_FORMAT;
        if (cid == UINT32_C(0x20746D66)) {
            if (got_fmt || csz < 16u || csz > 40u) return Z5II_WAV_ERR_FORMAT;
            uint8_t fmt[16];
            if (!read_exact(src, payload_pos, fmt, 16u)) return Z5II_WAV_ERR_IO;
            channels = rd_le16(fmt + 2u);
            rate = rd_le32(fmt + 4u);
            bps = rd_le16(fmt + 14u);
            uint16_t align = (uint16_t)(channels * 2u);
            if (rd_le16(fmt + 0u) != 1u || (channels != 1u && channels != 2u) ||
                rate != Z5II_WAV_SAMPLE_RATE || bps != 16u ||
                rd_le16(fmt + 12u) != align ||
                rd_le32(fmt + 8u) != Z5II_WAV_SAMPLE_RATE * (uint32_t)align)
                return Z5II_WAV_ERR_FORMAT;
            got_fmt = true;
        } else if (cid == UINT32_C(0x61746164)) {
            if (!got_fmt || got_data) return Z5II_WAV_ERR_FORMAT;
            data_off = payload_pos;
            data_len = csz;
            got_data = true;
            break;
        }
        pos = payload_pos + padded;
    }
    if (!got_fmt || !got_data) return Z5II_WAV_ERR_FORMAT;
    uint32_t frame_bytes = (uint32_t)channels * 2u;
    if (data_len % frame_bytes != 0u) return Z5II_WAV_ERR_FORMAT;
    uint32_t frames = data_len / frame_bytes;
    if (frames < Z5II_WAV_MIN_FRAMES || frames > Z5II_WAV_MAX_FRAMES)
        return Z5II_WAV_ERR_DURATION;

    s->info = (Z5iiWavInfo){ channels, bps, rate, frames, data_off, data_len, file_size };
    s->file_pos = data_off;
    s->hpf_enable = hpf_enable;
    s->limiter_enable = limiter_enable;
    s->open = true;
    return Z5II_WAV_OK;
}

static bool refill(Z5iiWavStream *s, const Z5iiWavSource *src) {
    uint32_t data_end = s->info.data_offset + s->info.data_bytes;
    if (s->file_pos >= data_end) { s->buf_off = s->buf_len = 0u; return false; }
    uint32_t avail = data_end - s->file_pos;
    uint32_t want = avail > Z5II_WAV_BUF_BYTES ? Z5II_WAV_BUF_BYTES : avail;
    want -= want % ((uint32_t)s->info.channels * 2u);
    if (!want || !read_exact(src, s->file_pos, s->buf, want)) return false;
    s->file_pos += want;
    s->buf_off = 0u;
    s->buf_len = want;
    return true;
}

static int16_t process_sample(Z5iiWavStream *s, unsigned ch, int32_t raw,
                              uint32_t frame_idx, uint32_t total_frames) {
    int32_t v = raw;
    if (s->hpf_enable) v = z5ii_hpf250_step(v, &s->hpf_x_prev[ch], &s->hpf_y_prev[ch]);
    if (s->limiter_enable) v = z5ii_soft_limit_m6db(v);
    uint32_t rem = (total_frames - 1u) - frame_idx;
    uint32_t edge = frame_idx < rem ? frame_idx : rem;
    if (edge < Z5II_WAV_FADE_FRAMES)
        v = (int32_t)(((int64_t)v * (int64_t)edge) / (int64_t)Z5II_WAV_FADE_FRAMES);
    if (v > 32767) v = 32767;
    else if (v < -32768) v = -32768;
    uint32_t av = (uint32_t)(v < 0 ? -(int64_t)v : (int64_t)v);
    if (av > s->peak_abs) s->peak_abs = av;
    s->sum_sq += (uint64_t)((int64_t)v * (int64_t)v);
    s->sample_count += 1u;
    return (int16_t)v;
}

Z5iiWavStatus z5ii_wav_read_frames(Z5iiWavStream *s,
                                   const Z5iiWavSource *src,
                                   int16_t *out_stereo_pcm,
                                   uint32_t max_frames,
                                   uint32_t *out_frames) {
    if (out_frames) *out_frames = 0u;
    if (!s || !src || !src->read_at || !out_stereo_pcm || !s->open) return Z5II_WAV_ERR_ARG;
    if (s->frames_done >= s->info.total_frames) return Z5II_WAV_EOF;
    uint32_t frame_bytes = (uint32_t)s->info.channels * 2u, produced = 0u;
    while (produced < max_frames && s->frames_done < s->info.total_frames) {
        if (s->buf_off + frame_bytes > s->buf_len && !refill(s, src)) return Z5II_WAV_ERR_IO;
        const uint8_t *p = s->buf + s->buf_off;
        int32_t l_raw = (int16_t)rd_le16(p);
        int32_t r_raw = (s->info.channels == 1u) ? l_raw : (int16_t)rd_le16(p + 2u);
        s->buf_off += frame_bytes;
        int16_t l = process_sample(s, 0u, l_raw, s->frames_done, s->info.total_frames);
        int16_t r = (s->info.channels == 1u) ? l
                  : process_sample(s, 1u, r_raw, s->frames_done, s->info.total_frames);
        if (s->info.channels == 1u) {
            s->sum_sq += (uint64_t)((int64_t)r * (int64_t)r);
            s->sample_count += 1u;
        }
        out_stereo_pcm[produced * 2u + 0u] = l;
        out_stereo_pcm[produced * 2u + 1u] = r;
        produced++;
        s->frames_done++;
    }
    if (out_frames) *out_frames = produced;
    return (s->frames_done >= s->info.total_frames) ? Z5II_WAV_EOF : Z5II_WAV_OK;
}

uint32_t z5ii_wav_rms_amp(const Z5iiWavStream *s) {
    return (s && s->sample_count) ? isqrt_u64(s->sum_sq / s->sample_count) : 0u;
}
