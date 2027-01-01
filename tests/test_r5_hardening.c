/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Host ASan/UBSan unit tests for v0.7.0-r5 hardening (z5ii_cfg_atomic,
 * z5ii_wav_stream, and H-05 WD_PRODUCER_STOP_TIMEOUT_MS). */
#include "z5ii_cfg_atomic.h"
#include "z5ii_wav_stream.h"
#include "wd_scan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned g_checks, g_fails;
#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { fprintf(stderr, "FAIL: %s\n", (msg)); g_fails++; } \
} while (0)

typedef struct {
    const char *name;
    bool used;
    uint32_t len;
    uint8_t data[Z5II_CFG_MAX_RECORD];
} MockFile;

typedef struct {
    MockFile files[4];
    Z5iiCardId card;
    bool live, power;
    int fail_rename_after_unlink;
    int fail_write_new;
    int fail_post_rename_read;
    const char *post_read_block;
} MockFs;

static MockFile *find_file(MockFs *m, const char *p, bool create) {
    for (int i = 0; i < 4; i++) {
        if (m->files[i].used && strcmp(m->files[i].name, p) == 0) return &m->files[i];
    }
    if (!create) return NULL;
    for (int i = 0; i < 4; i++) {
        if (!m->files[i].used) {
            m->files[i].used = true;
            m->files[i].name = p;
            m->files[i].len = 0;
            return &m->files[i];
        }
    }
    return NULL;
}

static bool m_live(void *ctx) { return ((MockFs *)ctx)->live; }
static bool m_power(void *ctx) { return ((MockFs *)ctx)->power; }
static bool m_cid(void *ctx, Z5iiCardId *out) { *out = ((MockFs *)ctx)->card; return true; }
static int m_read(void *ctx, const char *path, uint8_t *dst, uint32_t cap, uint32_t *out_len) {
    MockFs *m = (MockFs *)ctx;
    if (m->fail_post_rename_read && m->post_read_block && strcmp(path, m->post_read_block) == 0) {
        m->fail_post_rename_read = 0;
        return -1;
    }
    MockFile *f = find_file(m, path, false);
    if (!f) return 1;
    if (f->len > cap) return -1;
    memcpy(dst, f->data, f->len);
    *out_len = f->len;
    return 0;
}
static int m_write(void *ctx, const char *path, const uint8_t *src, uint32_t len) {
    MockFs *m = (MockFs *)ctx;
    if (m->fail_write_new && strstr(path, ".NEW")) return -1;
    MockFile *f = find_file(m, path, true);
    if (!f || len > sizeof(f->data)) return -1;
    memcpy(f->data, src, len);
    f->len = len;
    return 0;
}
static int m_unlink(void *ctx, const char *path) {
    MockFile *f = find_file((MockFs *)ctx, path, false);
    if (!f) return 1;
    f->used = false;
    return 0;
}
static int m_rename(void *ctx, const char *src, const char *dst) {
    MockFs *m = (MockFs *)ctx;
    MockFile *sf = find_file(m, src, false);
    if (!sf) return -1;
    (void)m_unlink(ctx, dst);
    if (m->fail_rename_after_unlink) {
        m->fail_rename_after_unlink = 0;
        return -1;
    }
    MockFile *df = find_file(m, dst, true);
    if (!df) return -1;
    df->len = sf->len;
    memcpy(df->data, sf->data, sf->len);
    sf->used = false;
    return 0;
}

static void test_cfg_atomic(void) {
    CHECK(z5ii_cfg_crc32("123456789", 9) == UINT32_C(0xCBF43926), "IEEE CRC32 vector");

    MockFs fs;
    memset(&fs, 0, sizeof(fs));
    fs.live = true;
    fs.power = true;
    fs.card.mount_gen = 7u;
    fs.card.cid_valid = true;
    for (unsigned i = 0; i < 16; i++) fs.card.cid[i] = (uint8_t)(0x10u + i);

    Z5iiCfgVfs vfs = { &fs, m_live, m_power, m_cid, m_read, m_write, m_rename, m_unlink };
    Z5iiCfgPaths paths = { "A:\\FENESTRA\\EMULORA.CFG", "A:\\FENESTRA\\EMULORA.NEW", "A:\\FENESTRA\\EMULORA.BAK" };
    uint8_t sc2[2][Z5II_CFG_MAX_RECORD];
    uint8_t sc3[3][Z5II_CFG_MAX_RECORD];
    Z5iiCfgHeader hdr;
    uint8_t out[64];
    bool committed = false, healed = false;

    const uint8_t p1[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const uint8_t p2[8] = { 9, 8, 7, 6, 5, 4, 3, 2 };
    uint16_t flags = (uint16_t)(Z5II_CFG_FLAG_BIND_CID | Z5II_CFG_FLAG_BIND_GEN);

    CHECK(z5ii_cfg_save_atomic(&vfs, &paths, &fs.card, 1u, flags, p1, 8u, sc2, &committed) == Z5II_CFG_OK, "save seq 1");
    CHECK(committed, "seq 1 committed");
    fs.power = false;
    CHECK(z5ii_cfg_recover_and_load(&vfs, &paths, &fs.card, sc3, &hdr, out, sizeof out, &healed) == Z5II_CFG_OK
          && !healed && !memcmp(out, p1, sizeof p1), "cold boot read without write power");
    CHECK(z5ii_cfg_save_atomic(&vfs, &paths, &fs.card, 2u, flags, p2, 8u, sc2, &committed) ==
          Z5II_CFG_ERR_POWER && !committed, "writes still require power");
    fs.power = true;

    fs.fail_rename_after_unlink = 1;
    committed = false;
    CHECK(z5ii_cfg_save_atomic(&vfs, &paths, &fs.card, 2u, flags, p2, 8u, sc2, &committed) == Z5II_CFG_ERR_IO, "injected crash");
    CHECK(!committed, "not marked committed");
    CHECK(find_file(&fs, paths.cfg_path, false) == NULL, ".CFG vanished after non-atomic unlink");
    CHECK(find_file(&fs, paths.new_path, false) != NULL, ".NEW preserved for boot recovery");
    fs.power = false;
    CHECK(z5ii_cfg_recover_and_load(&vfs, &paths, &fs.card, sc3, &hdr, out, sizeof out, &healed)
          == Z5II_CFG_RECOVERED_FROM_NEW && !healed && !memcmp(out, p2, sizeof p2) &&
          !find_file(&fs, paths.cfg_path, false), "low-power recovery is read-only");
    fs.power = true;

    CHECK(z5ii_cfg_recover_and_load(&vfs, &paths, &fs.card, sc3, &hdr, out, sizeof(out), &healed) == Z5II_CFG_RECOVERED_FROM_NEW,
          "recover from .NEW");
    CHECK(healed && hdr.seq == 2u && memcmp(out, p2, 8u) == 0, "recovered seq 2 payload");
    CHECK(find_file(&fs, paths.cfg_path, false) != NULL, ".CFG restored");

    find_file(&fs, paths.cfg_path, false)->data[10] ^= 0xFFu;
    CHECK(m_write(&fs, paths.new_path, (const uint8_t *)"BAD", 3) == 0, "write corrupt .NEW");
    healed = false;
    CHECK(z5ii_cfg_recover_and_load(&vfs, &paths, &fs.card, sc3, &hdr, out, sizeof(out), &healed) == Z5II_CFG_RECOVERED_FROM_BAK,
          "fallback to .BAK");
    CHECK(healed && hdr.seq == 1u && memcmp(out, p1, 8u) == 0, "recovered seq 1 from .BAK");

    /* Swap SD card (different 128-bit CID): update live fs.card for load check (fixes R294 mock bug). */
    Z5iiCardId orig = fs.card;
    Z5iiCardId other = orig;
    other.cid[5] ^= 0x01u;
    fs.card = other;
    CHECK(z5ii_cfg_recover_and_load(&vfs, &paths, &other, sc3, &hdr, out, sizeof(out), &healed) == Z5II_CFG_ERR_CID_MISMATCH,
          "CID swap rejected on load");
    fs.card = orig;
    CHECK(z5ii_cfg_save_atomic(&vfs, &paths, &other, 3u, flags, p2, 8u, sc2, &committed) == Z5II_CFG_ERR_MEDIA,
          "CID swap rejected on save");
}

typedef struct {
    const uint8_t *bytes;
    uint32_t size;
} MemSrc;

static int mem_read_at(void *ctx, uint64_t pos, uint8_t *dst, uint32_t len, uint32_t *out_got) {
    MemSrc *ms = (MemSrc *)ctx;
    if (pos >= ms->size) { *out_got = 0u; return 0; }
    uint32_t n = (uint32_t)(ms->size - pos);
    if (n > len) n = len;
    memcpy(dst, ms->bytes + pos, n);
    *out_got = n;
    return 0;
}

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}

static void test_wav_stream(void) {
    int32_t prev = -Z5II_LIM_CEIL - 1;
    for (int32_t x = -65535; x <= 65535; x += 257) {
        int32_t y = z5ii_soft_limit_m6db(x);
        CHECK(y >= -Z5II_LIM_CEIL && y <= Z5II_LIM_CEIL, "limiter ceiling");
        CHECK(y >= prev, "limiter monotonic");
        prev = y;
    }
    CHECK(z5ii_soft_limit_m6db(10000) == 10000, "linear below knee");
    CHECK(z5ii_soft_limit_m6db(-10000) == -10000, "linear neg below knee");

    int32_t xp = 0, yp = 0, last = 0;
    for (unsigned n = 0; n < 2000; n++) last = z5ii_hpf250_step(20000, &xp, &yp);
    CHECK(last < 50 && last > -50, "HPF blocks DC");

    uint32_t frames = 12000u;
    uint32_t junk_sz = 14u;
    uint32_t data_sz = frames * 2u;
    uint32_t file_sz = 12u + 24u + (8u + junk_sz) + (8u + data_sz);
    uint8_t *wav = (uint8_t *)calloc(1, file_sz);
    CHECK(wav != NULL, "alloc test wav");
    memcpy(wav + 0, "RIFF", 4); wr32(wav + 4, file_sz - 8u); memcpy(wav + 8, "WAVE", 4);
    memcpy(wav + 12, "fmt ", 4); wr32(wav + 16, 16u); wr16(wav + 20, 1u);
    wr16(wav + 22, 1u); wr32(wav + 24, 48000u); wr32(wav + 28, 96000u);
    wr16(wav + 32, 2u); wr16(wav + 34, 16u);
    memcpy(wav + 36, "JUNK", 4); wr32(wav + 40, junk_sz);
    uint32_t dp = 36u + 8u + junk_sz;
    memcpy(wav + dp, "data", 4); wr32(wav + dp + 4u, data_sz);
    for (uint32_t i = 0; i < frames; i++) {
        int16_t s = ((i % 48u) < 24u) ? 32000 : -32000;
        wr16(wav + dp + 8u + i * 2u, (uint16_t)s);
    }
    uint32_t crc = z5ii_cfg_crc32(wav, file_sz);

    MemSrc ms = { wav, file_sz };
    Z5iiWavSource src = { &ms, mem_read_at };
    Z5iiWavStream st;
    CHECK(z5ii_wav_open(&st, &src, file_sz, true, crc, true, true) == Z5II_WAV_OK, "open non-canonical WAV");
    CHECK(st.info.total_frames == frames, "frame count");

    int16_t pcm[256 * 2];
    uint32_t total = 0u;
    Z5iiWavStatus r;
    do {
        uint32_t got = 0u;
        r = z5ii_wav_read_frames(&st, &src, pcm, 256u, &got);
        total += got;
    } while (r == Z5II_WAV_OK);
    CHECK(r == Z5II_WAV_EOF && total == frames, "streamed all frames");
    CHECK(st.peak_abs <= Z5II_LIM_CEIL, "output peak <= -6 dBFS");
    CHECK(sizeof(st.buf) == 2048u, "exactly 2 KiB streaming buffer");
    CHECK(z5ii_wav_rms_amp(&st) > 0u, "RMS computed");
    free(wav);
}

static void test_h05_producer_stop_timeout(void) {
    CHECK(wd_standby_decision(1u, 0u, false, 0u, true, false, true) == 0, "wait while producer paused");
    CHECK(wd_standby_decision(1u, 0u, false, WD_PRODUCER_STOP_TIMEOUT_MS - 1u, true, false, true) == 0,
          "still waiting just before timeout");
    CHECK(wd_standby_decision(1u, 0u, false, WD_PRODUCER_STOP_TIMEOUT_MS, true, false, true) == -1,
          "H-05 exits standby loop at 5000 ms");
}

int main(void) {
    test_cfg_atomic();
    test_wav_stream();
    test_h05_producer_stop_timeout();
    printf("PASS test_r5_hardening: checks=%u fails=%u\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
