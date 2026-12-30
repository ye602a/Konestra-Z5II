/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 *
 * Konestra Z5II v0.6.0 — E3 Multi-Slot SD .wav Film Shutter & Wind Sound (+0U RAM Engine)
 * Target: Nikon Z5II C 1.20 (C 1.20 ROM verified)
 *
 * Global Optimum Selection (+0U vs 42_ +2U U227/U246):
 *   - ZERO new NOR units (+0U, saves -2U vs U227/U246, U29 = 0 B).
 *   - Multi-slot SD catalog: FENESTRA/SOUNDS/<name>.WAV (up to 8 film camera sound profiles,
 *     e.g. 01_Leica_M6_Wind.wav, 02_Nikon_FM2_Lever.wav, 03_Contax_G2_Motor.wav).
 *   - Hardened RIFF/WAV parser + linear resampler to 48 kHz stereo S16LE + 5 ms anti-click
 *     fade-out tail + 64-byte alignment (up to 600 ms = 115,200 B = 28,800 frames <= 65,535 DMA max).
 *   - Full P0-verified Z5II C 1.20 RAM property bindings (closing R270 M1 gap):
 *       0x0A03A587B0 : Dynamic PCM slot descriptors 0..7 (16 B each; slots 8/9 NEVER touched!)
 *       0x0A02E68938 : AUDIOAPL state (mask 0x31 = {0,4,5} -> immediate 0x220A=0 pre-suppress)
 *       0x0A03D200D8 : SHTSND D8 in-flight lock (defer all slot mutations while D8 != 0)
 *       0x0A03D200C8 : SHTSND exposure duration in us (>= 22,222 us -> slow-shutter bypass)
 *       0x0A03EB4EF0 : prop 0x220A shutter sound enable
 *       0x0A03EA8E90 : prop 0x02001BBA shutter sound type (0 -> slot 0/7)
 *       0x0A03EA8E70 : prop 0x1BB2 silent mode
 *       0x0A03A586A4 : shutter volume (1..5, respected & preserved)
 *       0x0A03EACF60 : prop 0x2100 continuous/release enable
 *       0x0A03EB4B64 : prop 0x2026 drive mode
 *       0x0A03EA63E8 : prop 0x02001A06 HSFC+ enable
 *       0x0A0408F4D0 : IMB layout selector (1 = HSFC+, 4 = Still)
 *       0x0A03E9DF50 : prop 0x06000600 Pixel Shift enable
 *       0x0A03E9C71C : prop 0x0600020F Shutter Speed mode (Bulb/Time)
 *       0x0A03435E28 : Still (0) vs Video (!=0) mode flag
 *       0x0A03EA2440 : prop 0x06000F3E Movie recording/mode state
 *   - Strict Pool 0 floor protection: 0 B at boot/idle (OFF by default); lazy PCM buffer
 *     checks Pool 0 free >= P0_FLOOR (7.50 MiB) + pcm_bytes + 128 before arming.
 */
#ifndef KONESTRA_EMULORA_E3_AUDIO_H
#define KONESTRA_EMULORA_E3_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Verified Z5II C 1.20 RAM addresses (all verified on C 1.20 ROM) */
#define EM_E3_NOR_UNIT_DELTA        0u
#define EM_E3_SLOT_COUNT            8u
#define EM_E3_SOUND_CATALOG_MAX     8u
#define EM_E3_SOUND_NAME_MAX        48u

#define EM_E3_VA_SLOTS_0_7          0x0A03A587B0ULL
#define EM_E3_VA_AF_BEEP_SLOT8      0x0A1C317980ULL /* NEVER TOUCHED */
#define EM_E3_VA_UI_BEEP_SLOT9      0x0A1C319800ULL /* NEVER TOUCHED */
#define EM_E3_VA_AUDIOAPL_STATE     0x0A02E68938ULL /* 0x40C83B68 */
#define EM_E3_VA_SHTSND_D8_LOCK     0x0A03D200D8ULL /* 0x40F6FFA0 */
#define EM_E3_VA_SHTSND_EXP_US      0x0A03D200C8ULL /* 0x40F6FCC0 (0xA03D200B8+16) */
#define EM_E3_VA_PROP_220A_EN       0x0A03EB4EF0ULL /* prop 0x220A */
#define EM_E3_VA_PROP_1BBA_TYPE     0x0A03EA8E90ULL /* prop 0x02001BBA */
#define EM_E3_VA_PROP_1BB2_SILENT   0x0A03EA8E70ULL /* prop 0x1BB2 */
#define EM_E3_VA_SHUTTER_VOL        0x0A03A586A4ULL /* 1..5 */
#define EM_E3_VA_PROP_2100_CONT     0x0A03EACF60ULL /* prop 0x2100 */
#define EM_E3_VA_PROP_2026_DRIVE    0x0A03EB4B64ULL /* prop 0x2026 */
#define EM_E3_VA_PROP_1A06_HSFC     0x0A03EA63E8ULL /* prop 0x02001A06 */
#define EM_E3_VA_IMB_LAYOUT_SEL     0x0A0408F4D0ULL /* 1=HSFC+, 4=Still */
#define EM_E3_VA_PROP_0600_PXLSHIFT 0x0A03E9DF50ULL /* prop 0x06000600 */
#define EM_E3_VA_PROP_020F_TV_MODE  0x0A03E9C71CULL /* prop 0x0600020F */
#define EM_E3_VA_VIDEO_MODE         0x0A03435E28ULL /* 0=Still */
#define EM_E3_VA_PROP_0F3E_MOVIE    0x0A03EA2440ULL /* prop 0x06000F3E */

#define EM_E3_APL_BUSY_MASK         0x31u /* bits 0, 4, 5 at 0x40E3119C */
#define EM_E3_PCM_ALIGN             64u
#define EM_E3_PCM_FRAME_BYTES       4u    /* 48 kHz stereo S16LE */
#define EM_E3_PCM_RATE_HZ           48000u
#define EM_E3_PCM_MAX_MS            600u
#define EM_E3_PCM_MAX_BYTES         115200u /* 28,800 frames * 4 B */
#define EM_E3_DMA_MAX_FRAMES        65535u
#define EM_E3_SLOW_SHUTTER_US       22222u  /* >= 1/45 s bypass */
#define EM_E3_POOL0_FLOOR           7864320u /* 7.50 MiB */
#define EM_E3_POOL0_RESERVE         128u

/* WAV parse error codes */
enum {
    EM_WAV_ERR_RIFF   = -1,
    EM_WAV_ERR_FORMAT = -2,
    EM_WAV_ERR_LENGTH = -3,
    EM_WAV_ERR_OUTPUT = -4
};

typedef struct {
    uint64_t pcm_ptr;
    uint32_t byte_len;
    uint32_t reserved;
} EmE3SlotDesc;
_Static_assert(sizeof(EmE3SlotDesc) == 16u, "Nikon 16-byte audio slot descriptor");

/* Full P0-bound Z5II C 1.20 RAM mirror for live hardware or offline test */
typedef struct {
    EmE3SlotDesc slots[EM_E3_SLOT_COUNT]; /* 0x0A03A587B0..+0x7F */
    uint64_t     af_beep_slot8_guard;     /* 0x0A1C317980 untouched sentinel */
    uint64_t     ui_beep_slot9_guard;     /* 0x0A1C319800 untouched sentinel */
    uint32_t     audioapl_state;          /* 0x0A02E68938 */
    uint32_t     shtsnd_d8_lock;          /* 0x0A03D200D8 */
    uint64_t     shtsnd_exp_us;           /* 0x0A03D200C8 */
    uint32_t     prop_220a_en;            /* 0x0A03EB4EF0 */
    uint32_t     prop_1bba_type;          /* 0x0A03EA8E90 */
    uint32_t     prop_1bb2_silent;        /* 0x0A03EA8E70 */
    uint32_t     shutter_vol;             /* 0x0A03A586A4 */
    uint32_t     prop_2100_cont;          /* 0x0A03EACF60 */
    uint32_t     prop_2026_drive;         /* 0x0A03EB4B64 */
    uint32_t     prop_1a06_hsfc;          /* 0x0A03EA63E8 */
    uint32_t     imb_layout_sel;          /* 0x0A0408F4D0 */
    uint32_t     prop_0600_pxlshift;      /* 0x0A03E9DF50 */
    uint32_t     prop_020f_tv_mode;       /* 0x0A03E9C71C (nonzero = Bulb/Time) */
    uint8_t      video_mode;              /* 0x0A03435E28 */
    uint32_t     prop_0f3e_movie;         /* 0x0A03EA2440 */
    uint8_t      disp_state;              /* 0/1 = LV/EVF, >=2 = Menu/Playback */
} EmE3C120Ram;

typedef struct {
    char     filename[EM_E3_SOUND_NAME_MAX]; /* e.g. "01_Leica_M6_Wind.wav" */
    char     title[EM_E3_SOUND_NAME_MAX];    /* e.g. "Leica M6 Wind" */
    uint32_t pcm_bytes;
    uint32_t duration_ms;
    uint8_t  valid;
} EmE3SoundMeta;

typedef enum {
    EM_E3_ST_IDLE        = 0,
    EM_E3_ST_ARMED       = 1,
    EM_E3_ST_SUPPRESSED  = 2, /* AUDIOAPL deadlock / silent / movie rec -> 0x220A=0 */
    EM_E3_ST_BYPASSED    = 3, /* Burst / HSFC+ / PixelShift / Slow / Bulb / Playback -> stock */
    EM_E3_ST_DEFERRED_D8 = 4, /* SHTSND D8 active -> defer mutation */
    EM_E3_ST_LOW_RAM     = 5, /* Pool 0 headroom < pcm_bytes above 7.50 MiB floor */
    EM_E3_ST_RETIRED     = 6  /* Hot-eject / Safe Mode -> permanently restored */
} EmE3Status;

typedef void (*EmE3CacheCleanFn)(const void *ptr, size_t len, void *ctx);

typedef struct {
    EmE3Status       status;
    uint8_t          initialized;
    uint8_t          backup_valid;
    uint8_t          slots_redirected;
    uint8_t          enabled;
    uint8_t          active_slot;        /* Selected index in catalog [0..count-1] */
    uint8_t          requested_vol;      /* 1..5 */

    uint32_t         catalog_count;
    EmE3SoundMeta    catalog[EM_E3_SOUND_CATALOG_MAX];

    uint64_t         active_pcm_addr;    /* 64 B aligned active PCM buffer */
    uint32_t         active_pcm_bytes;
    uint32_t         cache_clean_calls;
    uint32_t         deadlock_preventions;
    uint32_t         slot_switches;

    EmE3SlotDesc     orig_slots[EM_E3_SLOT_COUNT];
    uint32_t         orig_220a_en;
    uint32_t         orig_1bba_type;
    uint32_t         orig_vol;

    EmE3CacheCleanFn cache_clean;
    void            *cache_ctx;
} EmE3AudioEngine;

/* Pure RIFF/WAV decoder & resampler -> 48 kHz stereo S16LE with 5 ms fade-out tail.
 * Returns PCM byte count (<= 115,200 B, multiple of 4) on success, or negative EM_WAV_ERR_*. */
int em_e3_decode_wav_to_pcm(const uint8_t *wav_src, size_t wav_len,
                            uint8_t *pcm_dst, size_t dst_cap);

/* Exact match to C 1.20 ROM 0x40E31190..0x40E311A8 AUDIOAPL rejection mask 0x31 */
bool em_e3_is_apl_deadlock_state(uint32_t audioapl_state);

/* Verify Pool 0 free headroom strictly preserves >= 7.50 MiB P0_FLOOR */
bool em_e3_pool0_can_hold_pcm(uint32_t pool0_free_bytes, uint32_t pcm_bytes, bool uses_pool0);

/* Initialize engine, snapshot stock slots 0..7 and stock audio props (defaults to OFF = 0 B PCM) */
bool em_e3_init(EmE3AudioEngine *eng, const EmE3C120Ram *ram,
                EmE3CacheCleanFn cache_clean, void *cache_ctx);

/* Register a validated SD .wav entry in the 8-slot catalog (sorted by filename) */
bool em_e3_catalog_add(EmE3AudioEngine *eng, const char *filename,
                       const uint8_t *wav_src, size_t wav_len,
                       uint8_t *scratch_pcm, size_t scratch_cap);

/* Bind active 64B-aligned PCM buffer for selected slot (checks alignment, <=600ms, Pool 0 floor) */
bool em_e3_load_active_pcm(EmE3AudioEngine *eng, uint8_t slot_index,
                           uint64_t pcm_addr, uint32_t pcm_bytes,
                           uint32_t pool0_free_bytes, bool uses_pool0);

/* Periodic/boundary tick reading ALL P0-verified Z5II C 1.20 RAM fields */
EmE3Status em_e3_tick(EmE3AudioEngine *eng, EmE3C120Ram *ram);

/* Clean hot-eject / Safe Mode teardown (defers if D8 != 0 unless forced; restores slots 0..7) */
bool em_e3_hot_eject_revert(EmE3AudioEngine *eng, EmE3C120Ram *ram, bool force_immediate);

/* Exact model of P0 0x40E31BA4 sound_id -> PCM pointer (verifies 8/9 untouched, 10..25 NULL) */
uint64_t em_e3_resolve_sound_ptr(const EmE3C120Ram *ram, uint32_t sound_id);

#endif /* KONESTRA_EMULORA_E3_AUDIO_H */
