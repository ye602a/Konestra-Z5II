/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 *
 * Konestra Z5II v0.6.0 — E2 In-Camera Still Physical Post-Processing
 * (Halation + Luminance-Responsive Grain + Optional Vintage Date Stamp, 100% Pure RAW Preserved)
 * + 32-Slot Demand-Loaded EMULORA/<name>.2A Catalog & Pool 0 Arbiter
 *
 * Target: Nikon Z5II C 1.20 (C 1.20 ROM verified)
 * NOR Units: +2U (U231 + U245), ZERO overlap with 67_ 16U, U29 = 0 B.
 *   - U231: 0x40E7BED0 (STGJPEGA/B main JPEG encode dispatch, pre-image 0x97FF4514)
 *           0x40E7EAE0 (File header builder, pre-image 0x97E157B9)
 *           0x40E70CA0 (File write + EXIF mark, pre-image 0x97E18F4A)
 *   - U245: 0x40F5F4B8 (Still capture pre-clear source capture, pre-image 0x97FCE07B)
 *           0x40F5D060 (Release mode clear intercept, pre-image 0xB9000BBF)
 *
 * Real Camera RTC Date Source (C 1.20 ROM verified at 0x406DB044 & 0x40F484BC):
 *   - meta = *(request + 0x710)
 *   - meta + 0x2528: [uint16 year, uint8 month, day, hour, minute, second]
 *   - 100% synchronized with EXIF DateTimeOriginal; zero extra RTC syscalls or NOR units.
 *
 * Pool 0 RAM Budget:
 *   - Idle Pool 0 delta: 0 B heap (32-slot demand catalog saves ~10.1 KiB vs 65_ 16-slot static!)
 *   - Active single-shot scratch: 119,104 B (116.3 KiB <= 128 KiB), placed either in private
 *     IMB slab tail (0 B Pool 0!) OR arbitrated via Pool0 P0_EMULORA_POST (128 KiB, mutually
 *     exclusive with P0_SWAP/P0_SCOPE/P0_WIRELESS, enforcing >= 7.50 MiB P0_FLOOR).
 *   - Automatic zero-block bypass on burst/HSFC+/PixelShift/Video/RAW-only/low-batt/low-RAM.
 */
#ifndef KONESTRA_EMULORA_E2_POST_H
#define KONESTRA_EMULORA_E2_POST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

/* Priority & geometry invariants (match 42_/R214 SMP safety contract) */
enum {
    EM_E2_WTDG_PRIO      = 40,
    EM_E2_WORKER_PRIO    = 41, /* Higher number = lower priority -> yields to WTDG_C1/C2/C3 */
    EM_E2_FULL_W         = 6048,
    EM_E2_FULL_H1        = 4024,
    EM_E2_FULL_H2        = 4032,
    EM_E2_STRIPE_ROWS    = 32,
    EM_E2_MAX_FINE_W     = 378, /* ceil(6048/16) */
    EM_E2_MAX_FINE_H     = 252, /* ceil(4032/16) */
    EM_E2_MAX_WIDE_W     = 189,
    EM_E2_MAX_WIDE_H     = 126,
    EM_E2_WORK_BYTES     = ((378 * 252 + 189 * 126 + 63) & ~63), /* 119,104 B = 116.3 KiB */
    EM_E2_POOL0_FLOOR    = 7864320, /* 7.50 MiB strict Pool 0 floor */
    EM_E2_POOL0_SCRATCH  = 131072,  /* 128 KiB arbiter reservation if Pool 0 fallback used */
    EM_E2_POOL0_RESERVE  = 128,
    EM_E2_MIN_BATTERY    = 11,      /* Bypass if battery <= 10% */

    /* 32-slot demand-loaded EMULORA/<name>.2A catalog */
    EM_E2_RECIPE_LIMIT   = 32,
    EM_E2_RECIPE_NAME    = 48,
    EM_E2_2A51_MAGIC     = 0x31354132u, /* "2A51" LE */
    EM_E2_2A51_BODY_SZ   = 794u,
    EM_E2_2A51_FILE_SZ   = 806u
};

_Static_assert(EM_E2_WORKER_PRIO > EM_E2_WTDG_PRIO, "SMP workers must yield to watchdogs");
_Static_assert(EM_E2_WORK_BYTES == 119104, "Bounded 116.3 KiB halation scratch");
_Static_assert(EM_E2_WORK_BYTES <= EM_E2_POOL0_SCRATCH, "Scratch fits inside 128 KiB arbiter");

/* Control page slots in 0x401FF000 (disjoint from 67_ & E1) */
#define EM_V60_CTRL_SLOT_E2_POST   0x7F0u
#define EM_V60_CTRL_SLOT_E2_GATE   0x7F8u

/* P0-verified meta capture timestamp offsets (0x406DB044 & 0x40F484BC) */
#define EM_E2_META_RTC_OFFSET_PRI  0x2528u
#define EM_E2_META_RTC_OFFSET_ALT  0x2532u

typedef enum {
    EM_DATE_OFF        = 0, /* OFF by default! */
    EM_DATE_YY_MM_DD   = 1, /* '26 12 30 (Contax T2 / 35Ti quartz back) */
    EM_DATE_YYYY_MM_DD = 2, /* 2026 12 30 */
    EM_DATE_MM_DD_YY   = 3  /* 12 30 '26 */
} EmE2DateStyle;

typedef enum {
    EM_GRAIN_FINE   = 0,
    EM_GRAIN_MEDIUM = 1,
    EM_GRAIN_COARSE = 2
} EmE2GrainSize;

typedef enum {
    EM_SHOOT_UNKNOWN            = 0,
    EM_SHOOT_SINGLE_JPG         = 1, /* Eligible: Single-shot JPEG only */
    EM_SHOOT_SINGLE_RAW_JPG     = 2, /* Eligible ONLY for the .JPG member; .NEF 100% untouched! */
    EM_SHOOT_SINGLE_RAW_ONLY    = 3, /* Bypass: pure RAW */
    EM_SHOOT_BURST_CL           = 4, /* Bypass: never block burst */
    EM_SHOOT_BURST_CH           = 5,
    EM_SHOOT_BURST_CH_PLUS      = 6,
    EM_SHOOT_PRECAP             = 7,
    EM_SHOOT_HSFC_PLUS          = 8,
    EM_SHOOT_PIXEL_SHIFT        = 9,
    EM_SHOOT_HDR_OR_BRACKET     = 10,
    EM_SHOOT_VIDEO              = 11,
    EM_SHOOT_PLAYBACK_OR_RAWDEV = 12
} EmE2ShootKind;

typedef enum {
    EM_MEMBER_NONE        = 0,
    EM_MEMBER_MAIN_JPG    = 1, /* ONLY member ever eligible for E2 physical post-proc */
    EM_MEMBER_NEF_RAW     = 2, /* NEVER touched */
    EM_MEMBER_NEF_PREVIEW = 3, /* NEVER touched (keeps .NEF 100% byte-identical!) */
    EM_MEMBER_THUMBNAIL   = 4  /* NEVER touched */
} EmE2MemberKind;

typedef enum {
    EM_BYPASS_NONE         = 0,
    EM_BYPASS_DISABLED     = 1,
    EM_BYPASS_NOT_MAIN_JPG = 2,
    EM_BYPASS_NOT_SINGLE   = 3,
    EM_BYPASS_LOW_BATTERY  = 4,
    EM_BYPASS_LOW_RAM      = 5,
    EM_BYPASS_POOL_BUSY    = 6,
    EM_BYPASS_DEADLINE     = 7,
    EM_BYPASS_BAD_GEOMETRY = 8
} EmE2BypassReason;

/* Camera RTC date struct matching P0 meta+0x2528 layout */
typedef struct {
    uint16_t year;   /* 2000..2099 */
    uint8_t  month;  /* 1..12 */
    uint8_t  day;    /* 1..31 */
    uint8_t  hour;   /* 0..23 */
    uint8_t  minute; /* 0..59 */
    uint8_t  second; /* 0..59 */
} EmE2RtcDate;

/* User-configurable physical post-processing parameters (zero-init = safe defaults, Date OFF) */
typedef struct {
    uint8_t  enabled;            /* 1 = master enable for single-shot physical post-proc */
    uint8_t  halation_strength;  /* 0..100 (0 = off, default 65) */
    uint8_t  halation_thresh;    /* 160..240 Y threshold (default 192) */
    uint8_t  grain_strength;     /* 0..100 (0 = off, default 45) */
    uint8_t  grain_size;         /* EmE2GrainSize: 0=Fine, 1=Medium, 2=Coarse */
    uint8_t  dye_grain_enable;   /* 1 = add subtle organic Cb/Cr dye-cloud grain */
    uint8_t  date_style;         /* EmE2DateStyle: 0=OFF (default!), 1='YY MM DD, 2=YYYY MM DD, 3=MM DD 'YY */
    uint8_t  use_neon;           /* 1 = use AArch64 NEON path where compiled with NEON */
} EmE2Config;

typedef struct {
    EmE2ShootKind  shoot_kind;
    EmE2MemberKind member_kind;
    uint32_t       battery_pct;      /* 0..100 */
    uint32_t       pool0_free_bytes; /* Current RTOS Pool 0 free bytes */
    uint32_t       pool0_owner;      /* 0 = idle, nonzero = P0_SWAP/P0_WIRELESS/P0_SCOPE */
    uint8_t        imb_scratch_ready;/* 1 = scratch lives in private IMB slab (0 B Pool 0!) */
    uint32_t       budget_ms_left;   /* Remaining ms before shutter/encode deadline */
    uint32_t       width;
    uint32_t       height;
} EmE2GateInput;

/* Full-range BT.601 NV16 image job (Y: W*H bytes, UV interleaved CbCr: W*H bytes) */
typedef struct {
    uint8_t      *y;
    uint8_t      *uv;
    uint8_t      *work;       /* 64-byte aligned, >= EM_E2_WORK_BYTES (119,104 B) */
    size_t        y_bytes;
    size_t        uv_bytes;
    size_t        work_bytes;
    uint32_t      width;      /* Even, 64..6048, multiple of 16 */
    uint32_t      height;     /* Even, 64..4032 */
    uint32_t      seed;       /* Deterministic per-shot PRNG seed (e.g. frame_id ^ rtc) */
    EmE2Config    cfg;
    EmE2RtcDate   rtc_date;
} EmE2Job;

/* 32-slot demand-loaded EMULORA/<name>.2A catalog (reduces static RAM vs 65_ 16-slot array!) */
typedef struct {
    uint16_t control;
    uint16_t matrix[9];
    uint16_t h[6][32];
    uint16_t rgb[3][65];
} EmE2Table2A;
_Static_assert(sizeof(EmE2Table2A) == EM_E2_2A51_BODY_SZ, "Canonical 794 B 2A51 body");

typedef struct {
    char     filename[EM_E2_RECIPE_NAME]; /* e.g. "01_Velvia100.2A" */
    char     title[EM_E2_RECIPE_NAME];    /* Sanitized display title */
    uint32_t name_crc;
    uint32_t data_crc;
    uint8_t  c_slot_bind;                 /* 1..9 if C01..C09.2A, else 0 */
    uint8_t  valid;
} EmE2RecipeMeta;

typedef struct {
    uint32_t       count;
    uint32_t       active_index;
    EmE2RecipeMeta entries[EM_E2_RECIPE_LIMIT]; /* 32 * 108 B = 3,456 B */
    EmE2Table2A    active_table;                /* 794 B (1 active table in RAM!) */
    uint8_t        active_loaded;
} EmE2RecipeCatalog;

/* Helper: return safe default config (Halation=65, Thresh=192, Grain=45, Date=OFF!) */
EmE2Config em_e2_default_config(void);

/* Parse 7-byte Z5II meta+0x2528 capture timestamp with P0-exact clamping (0x406DB068) */
EmE2RtcDate em_e2_parse_meta_rtc(const uint8_t raw7[7]);

/* Strict single-shot JPEG-only gate: guarantees 100% pure RAW preservation & zero-block bypass */
bool em_e2_gate_allow(const EmE2Config *cfg, const EmE2GateInput *in, EmE2BypassReason *reason);

/* Prepare multi-scale highlight halation pyramid into job->work (119,104 B max) */
int em_e2_prepare(const EmE2Job *job);

/* Process one 32-row stripe (thread-safe across SMP priority-41 workers, zero tile seams) */
int em_e2_process_stripe(const EmE2Job *job, uint32_t stripe_idx);

/* Stamp optional vintage orange-red 7-segment LED date directly onto NV16 bottom-right */
int em_e2_apply_date_stamp(const EmE2Job *job);

/* Complete serial reference pipeline: prepare + all stripes + optional date stamp */
int em_e2_run_full(const EmE2Job *job);

/* 32-slot .2A validation & demand-loaded catalog management */
uint32_t em_e2_crc32(const uint8_t *data, size_t len);
bool em_e2_validate_2a51(const uint8_t *blob, size_t len, EmE2Table2A *out_table);
void em_e2_catalog_init(EmE2RecipeCatalog *cat);
bool em_e2_catalog_add(EmE2RecipeCatalog *cat, const char *filename,
                       const uint8_t *blob, size_t len);

#endif /* KONESTRA_EMULORA_E2_POST_H */
