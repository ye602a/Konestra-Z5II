/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "emulora_e3_audio.h"

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2u) << 16);
}

static bool tag_eq(const uint8_t *p, const char s[4]) {
    return p[0] == (uint8_t)s[0] && p[1] == (uint8_t)s[1] &&
           p[2] == (uint8_t)s[2] && p[3] == (uint8_t)s[3];
}

static int sample_to_s16(const uint8_t *b, unsigned bps_bytes) {
    if (bps_bytes == 1u) return ((int)b[0] - 128) * 256;
    /* Take top 16 bits for 16/24/32-bit signed LE PCM */
    uint16_t u = rd16(b + bps_bytes - 2u);
    return (int)(u ^ 0x8000u) - 32768;
}

static void clean_cache(EmE3AudioEngine *eng, const void *ptr, size_t len) {
    if (eng && eng->cache_clean && ptr && len > 0u) {
        eng->cache_clean(ptr, len, eng->cache_ctx);
        eng->cache_clean_calls++;
    }
}

int em_e3_decode_wav_to_pcm(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    if (!src || n < 12u || n - 8u > UINT32_MAX ||
        !tag_eq(src, "RIFF") || rd32(src + 4u) != n - 8u || !tag_eq(src + 8u, "WAVE")) {
        return EM_WAV_ERR_RIFF;
    }
    const uint8_t *data = NULL;
    unsigned rate = 0u, channels = 0u, bps_bytes = 0u, step = 0u, frames = 0u;
    for (size_t i = 12u; i < n;) {
        if (n - i < 8u) return EM_WAV_ERR_RIFF;
        const uint8_t *chk = src + i;
        const uint8_t *pay = chk + 8u;
        size_t len = rd32(chk + 4u);
        i += 8u;
        if (len > n - i || ((len & 1u) && len == n - i)) return EM_WAV_ERR_RIFF;
        if (tag_eq(chk, "fmt ")) {
            if (rate || (len != 16u && len != 18u) || (len == 18u && rd16(pay + 16u) != 0u) ||
                rd16(pay) != 1u) {
                return EM_WAV_ERR_FORMAT;
            }
            channels = rd16(pay + 2u);
            rate = rd32(pay + 4u);
            unsigned bits = rd16(pay + 14u);
            if ((channels != 1u && channels != 2u) || rate < 8000u || rate > 48000u ||
                bits < 8u || bits > 32u || (bits % 8u) != 0u) {
                return EM_WAV_ERR_FORMAT;
            }
            bps_bytes = bits / 8u;
            step = channels * bps_bytes;
            if (rd16(pay + 12u) != step || rd32(pay + 8u) != rate * step) {
                return EM_WAV_ERR_FORMAT;
            }
        } else if (tag_eq(chk, "data")) {
            if (data || !rate || !len || (len % step) != 0u) return EM_WAV_ERR_FORMAT;
            if (len / step > (rate * EM_E3_PCM_MAX_MS) / 1000u) return EM_WAV_ERR_LENGTH;
            data = pay;
            frames = (unsigned)(len / step);
        }
        i += len + (len & 1u);
    }
    if (!data || !frames) return EM_WAV_ERR_FORMAT;

    uint64_t total64 = ((uint64_t)frames * EM_E3_PCM_RATE_HZ + rate / 2u) / rate;
    if (total64 == 0u || total64 > EM_E3_DMA_MAX_FRAMES) return EM_WAV_ERR_LENGTH;
    uint32_t total = (uint32_t)total64;
    uint32_t out_bytes = total * EM_E3_PCM_FRAME_BYTES;
    if (out_bytes > EM_E3_PCM_MAX_BYTES) return EM_WAV_ERR_LENGTH;

    uintptr_t a = (uintptr_t)src, b = (uintptr_t)dst;
    if (!dst || cap < out_bytes || (a <= b ? b - a < n : a - b < out_bytes)) {
        return EM_WAV_ERR_OUTPUT;
    }

    /* 5 ms (240 frames @ 48 kHz) linear fade-out tail prevents speaker DC click */
    uint32_t fade = total < 240u ? total : 240u;
    for (uint32_t j = 0u; j < total; j++) {
        uint64_t phase = (uint64_t)j * rate;
        uint32_t k = (uint32_t)(phase / EM_E3_PCM_RATE_HZ);
        uint32_t rem = (uint32_t)(phase % EM_E3_PCM_RATE_HZ);
        if (k >= frames) k = frames - 1u;
        const uint8_t *l = data + (size_t)k * step;
        const uint8_t *r = (k + 1u < frames) ? (l + step) : l;
        for (unsigned c = 0u; c < 2u; c++) {
            unsigned off = (channels == 1u) ? 0u : (c * bps_bytes);
            int64_t v = (int64_t)sample_to_s16(l + off, bps_bytes) * (int64_t)(EM_E3_PCM_RATE_HZ - rem)
                      + (int64_t)sample_to_s16(r + off, bps_bytes) * (int64_t)rem;
            int x = (int)((v + (v < 0 ? -24000 : 24000)) / 48000);
            if (total - j <= fade) {
                x = (x * (int)(total - j - 1u)) / (int)(fade > 1u ? fade - 1u : 1u);
            }
            if (x < -32768) x = -32768;
            if (x > 32767) x = 32767;
            uint16_t w = (uint16_t)(int16_t)x;
            dst[(size_t)j * 4u + c * 2u] = (uint8_t)(w & 0xFFu);
            dst[(size_t)j * 4u + c * 2u + 1u] = (uint8_t)(w >> 8);
        }
    }
    return (int)out_bytes;
}

bool em_e3_is_apl_deadlock_state(uint32_t audioapl_state) {
    return (audioapl_state <= 5u) && (((1u << audioapl_state) & EM_E3_APL_BUSY_MASK) != 0u);
}

bool em_e3_pool0_can_hold_pcm(uint32_t pool0_free_bytes, uint32_t pcm_bytes, bool uses_pool0) {
    if (pcm_bytes < EM_E3_PCM_FRAME_BYTES || pcm_bytes > EM_E3_PCM_MAX_BYTES) return false;
    if ((pcm_bytes % EM_E3_PCM_FRAME_BYTES) != 0u) return false;
    if (!uses_pool0) return true;
    return pool0_free_bytes >= (EM_E3_POOL0_FLOOR + pcm_bytes + EM_E3_POOL0_RESERVE);
}

bool em_e3_init(EmE3AudioEngine *eng, const EmE3C120Ram *ram,
                EmE3CacheCleanFn cache_clean, void *cache_ctx) {
    if (!eng || !ram) return false;
    uint8_t *p = (uint8_t *)eng;
    for (size_t i = 0u; i < sizeof(*eng); i++) p[i] = 0u;

    for (unsigned i = 0u; i < EM_E3_SLOT_COUNT; i++) eng->orig_slots[i] = ram->slots[i];
    eng->orig_220a_en = ram->prop_220a_en;
    eng->orig_1bba_type = ram->prop_1bba_type;
    eng->orig_vol = ram->shutter_vol;
    eng->requested_vol = (ram->shutter_vol >= 1u && ram->shutter_vol <= 5u)
                         ? (uint8_t)ram->shutter_vol : 3u;
    eng->cache_clean = cache_clean;
    eng->cache_ctx = cache_ctx;
    eng->backup_valid = 1u;
    eng->initialized = 1u;
    eng->enabled = 0u; /* Strictly OFF at boot -> 0 B PCM allocated in Pool 0! */
    eng->status = EM_E3_ST_IDLE;
    return true;
}

static char upper_ch(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static bool fname_less_ci(const char *a, const char *b) {
    while (*a && upper_ch(*a) == upper_ch(*b)) { a++; b++; }
    return upper_ch(*a) < upper_ch(*b);
}

bool em_e3_catalog_add(EmE3AudioEngine *eng, const char *filename,
                       const uint8_t *wav_src, size_t wav_len,
                       uint8_t *scratch_pcm, size_t scratch_cap) {
    if (!eng || !eng->initialized || !filename || !wav_src || !scratch_pcm) return false;
    if (eng->catalog_count >= EM_E3_SOUND_CATALOG_MAX) return false;

    size_t flen = 0u;
    while (filename[flen] && flen < EM_E3_SOUND_NAME_MAX - 1u) flen++;
    if (flen < 5u || filename[flen] != '\0') return false;
    if (filename[flen - 4u] != '.' || upper_ch(filename[flen - 3u]) != 'W' ||
        upper_ch(filename[flen - 2u]) != 'A' || upper_ch(filename[flen - 1u]) != 'V') {
        return false;
    }

    int pcm_bytes = em_e3_decode_wav_to_pcm(wav_src, wav_len, scratch_pcm, scratch_cap);
    if (pcm_bytes <= 0) return false;

    EmE3SoundMeta m;
    uint8_t *mp = (uint8_t *)&m;
    for (size_t i = 0u; i < sizeof(m); i++) mp[i] = 0u;
    for (size_t i = 0u; i <= flen; i++) m.filename[i] = filename[i];

    size_t start = (flen > 7u && filename[0] >= '0' && filename[0] <= '9' &&
                    filename[1] >= '0' && filename[1] <= '9' && filename[2] == '_') ? 3u : 0u;
    size_t out_n = 0u;
    for (size_t i = start; i < flen - 4u && out_n < EM_E3_SOUND_NAME_MAX - 1u; i++) {
        char c = filename[i];
        m.title[out_n++] = (c == '_') ? ' ' : c;
    }
    m.title[out_n] = '\0';
    m.pcm_bytes = (uint32_t)pcm_bytes;
    m.duration_ms = ((uint32_t)pcm_bytes * 1000u) / (EM_E3_PCM_RATE_HZ * EM_E3_PCM_FRAME_BYTES);
    m.valid = 1u;

    uint32_t pos = eng->catalog_count;
    while (pos > 0u && fname_less_ci(m.filename, eng->catalog[pos - 1u].filename)) {
        eng->catalog[pos] = eng->catalog[pos - 1u];
        pos--;
    }
    eng->catalog[pos] = m;
    eng->catalog_count++;
    return true;
}

bool em_e3_load_active_pcm(EmE3AudioEngine *eng, uint8_t slot_index,
                           uint64_t pcm_addr, uint32_t pcm_bytes,
                           uint32_t pool0_free_bytes, bool uses_pool0) {
    if (!eng || !eng->initialized || eng->status == EM_E3_ST_RETIRED) return false;
    if (slot_index >= eng->catalog_count || !eng->catalog[slot_index].valid) return false;
    if (pcm_addr == 0u || (pcm_addr & (EM_E3_PCM_ALIGN - 1u)) != 0u) return false;
    if (!em_e3_pool0_can_hold_pcm(pool0_free_bytes, pcm_bytes, uses_pool0)) {
        eng->status = EM_E3_ST_LOW_RAM;
        return false;
    }
    eng->active_slot = slot_index;
    eng->active_pcm_addr = pcm_addr;
    eng->active_pcm_bytes = pcm_bytes;
    eng->slot_switches++;
    /* Force slot table re-clean on next safe tick when D8 == 0 */
    eng->slots_redirected = 0u;
    clean_cache(eng, (const void *)(uintptr_t)pcm_addr, pcm_bytes);
    return true;
}

static void restore_stock(EmE3AudioEngine *eng, EmE3C120Ram *ram, bool force_220a_zero) {
    if (!eng->backup_valid) return;
    if (eng->slots_redirected) {
        for (unsigned i = 0u; i < EM_E3_SLOT_COUNT; i++) ram->slots[i] = eng->orig_slots[i];
        clean_cache(eng, ram->slots, sizeof(ram->slots));
        eng->slots_redirected = 0u;
    }
    ram->prop_1bba_type = eng->orig_1bba_type;
    if (force_220a_zero) {
        ram->prop_220a_en = 0u;
    } else {
        ram->prop_220a_en = eng->orig_220a_en;
        ram->shutter_vol = eng->orig_vol;
    }
}

EmE3Status em_e3_tick(EmE3AudioEngine *eng, EmE3C120Ram *ram) {
    if (!eng || !ram || !eng->initialized) return EM_E3_ST_IDLE;
    if (eng->status == EM_E3_ST_RETIRED) return EM_E3_ST_RETIRED;

    /* Priority 1: Pre-suppress 0x220A=0 on AUDIOAPL deadlock states {0,4,5},
     * Silent Mode (0x1BB2), or Video/Movie Rec (0xA03435E28 / 0x06000F3E) */
    bool apl_deadlock = em_e3_is_apl_deadlock_state(ram->audioapl_state);
    bool silent = (ram->prop_1bb2_silent != 0u);
    bool movie_busy = (ram->video_mode != 0u) || (ram->prop_0f3e_movie != 0u);
    if (apl_deadlock || silent || movie_busy) {
        if (ram->prop_220a_en != 0u || eng->status == EM_E3_ST_ARMED) {
            eng->deadlock_preventions++;
        }
        ram->prop_220a_en = 0u;
        if (ram->shtsnd_d8_lock == 0u && eng->slots_redirected) {
            for (unsigned i = 0u; i < EM_E3_SLOT_COUNT; i++) ram->slots[i] = eng->orig_slots[i];
            clean_cache(eng, ram->slots, sizeof(ram->slots));
            eng->slots_redirected = 0u;
        }
        /* Preserve stock shutter_vol during suppression */
        eng->status = EM_E3_ST_SUPPRESSED;
        return eng->status;
    }

    /* Priority 2: Never mutate slot descriptors while SHTSND D8 DMA is mid-flight */
    if (ram->shtsnd_d8_lock != 0u) {
        eng->status = EM_E3_ST_DEFERRED_D8;
        return eng->status;
    }

    /* Priority 3: Disabled or no active PCM loaded -> clean restore */
    if (!eng->enabled || eng->active_pcm_addr == 0u || eng->active_pcm_bytes == 0u) {
        restore_stock(eng, ram, false);
        eng->status = EM_E3_ST_IDLE;
        return eng->status;
    }

    /* Priority 4: Full P0-verified C120 bypass checks:
     *   - Continuous/Burst (0x2100 != 0 or 0x2026 != 0)
     *   - HSFC+ (0x02001A06 != 0 or IMB layout == 1)
     *   - Pixel Shift (0x06000600 != 0)
     *   - Slow Shutter (>= 1/45 s = 22,222 us) or Bulb/Time (0x0600020F != 0)
     *   - Menu / Playback display state (>= 2) */
    bool bypass = (ram->prop_2100_cont != 0u) ||
                  (ram->prop_2026_drive != 0u) ||
                  (ram->prop_1a06_hsfc != 0u) ||
                  (ram->imb_layout_sel == 1u) ||
                  (ram->prop_0600_pxlshift != 0u) ||
                  (ram->prop_020f_tv_mode != 0u) ||
                  (ram->shtsnd_exp_us >= EM_E3_SLOW_SHUTTER_US) ||
                  (ram->disp_state > 1u);
    if (bypass) {
        restore_stock(eng, ram, false);
        eng->status = EM_E3_ST_BYPASSED;
        return eng->status;
    }

    /* Priority 5: Arm slots 0..7 with custom 600ms PCM (slots 8/9 NEVER touched!) */
    if (!eng->slots_redirected) {
        for (unsigned i = 0u; i < EM_E3_SLOT_COUNT; i++) {
            ram->slots[i].pcm_ptr = eng->active_pcm_addr;
            ram->slots[i].byte_len = eng->active_pcm_bytes;
            ram->slots[i].reserved = 0u;
        }
        clean_cache(eng, ram->slots, sizeof(ram->slots));
        eng->slots_redirected = 1u;
    }

    uint32_t vol = eng->requested_vol;
    if (vol < 1u) vol = 1u;
    if (vol > 5u) vol = 5u;
    ram->prop_1bba_type = 0u;
    ram->shutter_vol = vol;
    ram->prop_220a_en = 1u;
    eng->status = EM_E3_ST_ARMED;
    return eng->status;
}

bool em_e3_hot_eject_revert(EmE3AudioEngine *eng, EmE3C120Ram *ram, bool force_immediate) {
    if (!eng || !ram || !eng->initialized) return false;
    if (eng->status == EM_E3_ST_RETIRED) return true;
    /* Defer slot pointer revert while hardware DMA is mid-flight unless forced */
    if (!force_immediate && ram->shtsnd_d8_lock != 0u) {
        ram->prop_220a_en = 0u;
        eng->status = EM_E3_ST_DEFERRED_D8;
        return false;
    }
    bool keep_zero = em_e3_is_apl_deadlock_state(ram->audioapl_state);
    restore_stock(eng, ram, keep_zero);
    eng->enabled = 0u;
    eng->active_pcm_addr = 0u;
    eng->active_pcm_bytes = 0u;
    eng->status = EM_E3_ST_RETIRED;
    return true;
}

uint64_t em_e3_resolve_sound_ptr(const EmE3C120Ram *ram, uint32_t sound_id) {
    if (!ram) return 0u;
    if (sound_id <= 5u) return ram->slots[sound_id].pcm_ptr;
    if (sound_id == 6u) return ram->slots[7].pcm_ptr; /* 0x0A03A58820 */
    if (sound_id == 7u) return ram->slots[6].pcm_ptr; /* 0x0A03A58810 */
    if (sound_id == 8u) return ram->af_beep_slot8_guard; /* 0x0A1C317980 untouched */
    if (sound_id == 9u) return ram->ui_beep_slot9_guard; /* 0x0A1C319800 untouched */
    return 0u; /* sound_id 10..25 return NULL in Z5II C 1.20 */
}
