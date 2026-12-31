#include <stdatomic.h>
/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — Real Z5II C 1.20 Event Bridge for 62_ 720x280 LongExp UI
 *
 * Bridges 62_'s finalized 720x280 Darkroom/AstroNight 2B Precision Vernier & 2C
 * Pure-Black renderer (Le720Session) to verified Nikon Z5II C 1.20 ROM events:
 *
 *   1. Non-consuming Event Hook (+1U U65 @ 0x40418668, pre-image 0xF9400FF6):
 *      Observes 20 B event 0x04080024 payload at 0xA0341D380 AFTER Nikon's
 *      0x403E9F38 succeeds and BEFORE Nikon branches on 0x2018 == 1 at 0x4041867C.
 *      Supports both event-driven SPSC ring AND +0U passive polling mode.
 *   2. Strict Activation Gate:
 *      - Normal shutter (2018 == 0): ONLY activates if 0x07000205 raw <= -24 (>= 2.0s;
 *        also requires a live countdown latch and lit internal panel).
 *      - Extended d7 (2018 == 1): activates for initial20c2 >= 4s..900s.
 *      - Bulb (2018 == 2) & Time (2018 == 3): count-up from 0.0s with optional target_s.
 *      - LENR (msg[0x0C] != 0): independent serial generation with 45-deg danger hatch.
 *   3. Deterministic Screen Clear & Redraw Lifecycle:
 *      - Validates OpenVG live context (0xA02E4A118 == 1 && 0xA02E4A110 != 0).
 *      - Flushes DC CVAC on active 201,600 B VG_A_8 front plane before 0x402F3AF4.
 *      - Synchronous image submission consumes the plane. Erase is a separate
 *        GRAPHIC IPC against the same active OSD, never an A8 image.
 *   4. Pool 0 Arbiter Safety:
 *      - Mutually exclusive P0_LONGEXP lock against P0_SWAP / P0_WIRELESS / P0_SCOPE.
 *      - Requires remaining >= 7,864,320 + 403,200 + 524,288 = 8,791,808 B.
 */
#ifndef KONESTRA_LONGEXP_Z5II_BRIDGE_H
#define KONESTRA_LONGEXP_Z5II_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "longexp_720x280.h"

/* Verified Z5II C 1.20 C 1.20 ROM addresses & pre-images */
#define LE_Z5II_HOOK_U65_VA       UINT64_C(0x40418668) /* U65: ldr x22, [sp, #24] */
#define LE_Z5II_HOOK_U65_PREIMAGE UINT32_C(0xF9400FF6)
#define LE_Z5II_HOOK_U65_UNIT     65u
#define LE_Z5II_EVENT_ID          UINT32_C(0x04080024) /* j = 0x2B @ 0x429A6888 */
#define LE_Z5II_MSG_BUF_VA        UINT64_C(0xA0341D380) /* 20 B message payload */
#define LE_Z5II_RAM_TYPE2018      UINT64_C(0xA03EB4B20) /* prop 0x00002018 (0..4) */
#define LE_Z5II_RAM_SHUTTER_RAW   UINT64_C(0xA03E9C6F4) /* prop 0x07000205 (i32) */
#define LE_Z5II_RAM_INIT20C2      UINT64_C(0xA03EB4DE4) /* prop 0x000020C2 (u32 s) */
#define LE_Z5II_RAM_LEFT24CE      UINT64_C(0xA03EB5294) /* prop 0x000024CE (u32 s) */
#define LE_Z5II_RAM_LENR_EN       UINT64_C(0xA03E9D094) /* prop 0x06000529 (u32) */
#define LE_Z5II_RAM_GUI_ACTIVE    UINT64_C(0xA03435D29) /* u8 GUI longexp/LENR latch */
#define LE_Z5II_RAM_GUI_GATE_0    UINT64_C(0xA03460800) /* u32 gate word 0 */
#define LE_Z5II_RAM_GUI_GATE_1    UINT64_C(0xA03460804) /* u32 gate word 1 */
#define LE_Z5II_RAM_CAP_STATE     UINT64_C(0xA03D2047C) /* u32 CaptureService state */
#define LE_Z5II_RAM_VG_ACTIVE     UINT64_C(0xA02E4A118) /* u32 OpenVG live == 1 */
#define LE_Z5II_RAM_VG_CTX        UINT64_C(0xA02E4A110) /* u64 OpenVG ctx != 0 */
#define LE_Z5II_FN_VG_DRAW        UINT64_C(0x402F3AF4)  /* OpenVG draw entry */
#define LE_Z5II_FN_VG_CLEAR       UINT64_C(0x402F190C)
#define LE_Z5II_FN_VG_FINISH      UINT64_C(0x402F1248)
#define LE_Z5II_FN_VG_QUERY       UINT64_C(0x402F0AD8)
#define LE_Z5II_RAM_GRAPHIC_TID   UINT64_C(0xA02FB9D38)
#define LE_Z5II_RAM_SURFACE_LIST  UINT64_C(0xA02FB9D70)
#define LE_Z5II_RAM_SURFACE_ID    UINT64_C(0xA02FB9D80)

/* Same layout as C120 caller 403383AC. xywh in top-left coordinates.
 * 402F190C flips y using query(2). The last pair selects the default
 * conversion, not a layer. 402F2714 uses the current surface and sets
 * VG_CLEAR_COLOR from the zero float vector at 41F1D230. */
typedef struct {
    int32_t x, y, width, height;
    uint32_t reserved, use_path, src, dst;
} LeZ5iiClear;
_Static_assert(sizeof(LeZ5iiClear)==32, "C120 clear IPC");

enum {
    LE_Z5II_RING_CAP        = 16u,       /* power-of-2 lock-free SPSC ring */
    LE_Z5II_TYPE_NORMAL     = 0u,        /* prop 0x2018 == 0 */
    LE_Z5II_TYPE_EXTENDED   = 1u,        /* prop 0x2018 == 1 (d7 4..900s) */
    LE_Z5II_TYPE_BULB       = 2u,        /* prop 0x2018 == 2 */
    LE_Z5II_TYPE_TIME       = 3u,        /* prop 0x2018 == 3 */
    LE_Z5II_TYPE_X200       = 4u,        /* prop 0x2018 == 4 */

    LE_Z5II_P0_FLOOR        = 7864320u,  /* 7.5 MiB hard floor (67_ pool0_arbiter.h) */
    LE_Z5II_P0_HEADROOM     = 524288u,   /* +512 KiB safety reserve */
    LE_Z5II_P0_MIN_FREE     = LE_Z5II_P0_FLOOR + LE720_DOUBLE_BYTES + LE_Z5II_P0_HEADROOM, /* 8,791,808 B */

    LE_Z5II_CAP_IDLE        = 0u,
    LE_Z5II_CAP_BULB_OPEN   = 1u,        /* Verified at 0x40F75B14 / 0x40F75B44 */
    LE_Z5II_CAP_TIMED_A     = 3u,
    LE_Z5II_CAP_TIMED_B     = 4u,
    LE_Z5II_CAP_CLOSING     = 5u,
    LE_Z5II_CAP_TEARDOWN    = 6u,
};

typedef enum {
    LE_BRIDGE_IDLE      = 0,
    LE_BRIDGE_ACTIVE    = 1,
    LE_BRIDGE_DRAINED   = 2
} LeBridgePhase;

/* Snapshot of live Z5II RAM state + hardware safety flags */
typedef struct {
    uint32_t now_ds;        /* 10 Hz monotonic clock (deciseconds) */
    uint32_t type2018;      /* 0xA03EB4B20 */
    int32_t  shutter_raw;   /* 0xA03E9C6F4 (0x07000205) */
    uint32_t init20c2;      /* 0xA03EB4DE4 */
    uint32_t left24ce;      /* 0xA03EB5294 */
    uint32_t lenr_en_0529;  /* 0xA03E9D094 */
    uint32_t cap_state;     /* 0xA03D2047C */
    uint32_t vg_active;     /* 0xA02E4A118 */
    uint64_t vg_ctx;        /* 0xA02E4A110 */
    uint8_t  gui_active;    /* 0xA03435D29 */
    uint8_t  sub_ms;        /* 0..99 ms sub-decisecond phase */
    uint8_t  card_present;  /* 1 = SD present & healthy */
    uint8_t  card_ejecting; /* 1 = hot-eject / format / unmount in progress */
    uint8_t  standby_or_off;/* 1 = standby / power-down */
    uint8_t  safe_mode;     /* 1 = Safe Mode latched */
    uint8_t  ui_blocked;    /* 1 = Menu / Playback / Display switch active */
    uint8_t  display_on;  /* DU1 clock, selected output, OSD and slot 0 */
    uint8_t  surface_id;
} LeZ5iiLiveState;

#ifdef __aarch64__
/* Called only while the GUI owns a visible APPLV panel. Avoid the raw
 * fallback if GRAPHIC is absent, and selector 2's record-zero fallback
 * if a display switch has left the active id outside the 33-entry list. */
static inline bool le_z5ii_target_ready(const LeZ5iiLiveState *live) {
    uintptr_t list=*(volatile uintptr_t *)LE_Z5II_RAM_SURFACE_LIST;
    if (!list || *(volatile int16_t *)LE_Z5II_RAM_GRAPHIC_TID<=0 ||
        *(volatile uint32_t *)LE_Z5II_RAM_VG_ACTIVE!=1u ||
        *(volatile uintptr_t *)LE_Z5II_RAM_VG_CTX!=live->vg_ctx ||
        *(volatile uint8_t *)LE_Z5II_RAM_SURFACE_ID!=live->surface_id) return false;
    for (unsigned i=0;i<33;i++) {
        if (*(volatile uint8_t *)(list+i*24+8)!=live->surface_id) continue;
        uint64_t size=0;
        return !((int (*)(unsigned,uint64_t *))LE_Z5II_FN_VG_QUERY)(2,&size) &&
               size==(LE720_LCD_W | (LE720_LCD_H << 16)) &&
               *(volatile uint8_t *)LE_Z5II_RAM_SURFACE_ID==live->surface_id;
    }
    return false;
}

static inline void le_z5ii_native_clear(const LeZ5iiClear *cmd) {
    /* 402F1A0C returns the IPC mutex release, not a rendering status. */
    ((void (*)(const LeZ5iiClear *))LE_Z5II_FN_VG_CLEAR)(cmd);
    ((void (*)(void))LE_Z5II_FN_VG_FINISH)();
}
#endif

/* Raw event queued from U65 0x40418668 non-consuming observer */
typedef struct {
    uint8_t  msg[20];       /* Exact 20 B payload copied from 0xA0341D380 */
    uint32_t now_ds;
    uint32_t type2018;
    int32_t  shutter_raw;
    uint32_t init20c2;
    uint32_t left24ce;
    uint32_t lenr_en_0529;
    uint32_t cap_state;
} LeZ5iiEventItem;

/* Platform operations injected for bare-metal Z5II or host/Unicorn verification */
typedef struct {
    void *ctx;
    bool (*pool0_try_acquire)(void *ctx, uint32_t min_free_bytes);
    void (*pool0_release)(void *ctx);
    void *(*pool0_alloc)(size_t bytes, void *ctx);
    void (*pool0_free)(void *ptr, size_t bytes, void *ctx);
    void (*dcache_cvac)(const void *addr, size_t len);
    bool (*vg_submit)(const LeZ5iiLiveState *live, const Le720VgCmd *cmd);
    bool (*vg_clear)(const LeZ5iiLiveState *live, const LeZ5iiClear *cmd);
    bool (*validate_va)(void *ctx, uint64_t va, size_t bytes);
} LeZ5iiPlatformOps;

typedef struct {
    Le720Session session;
    LeZ5iiPlatformOps ops;
    LeZ5iiEventItem ring[LE_Z5II_RING_CAP];
    _Atomic uint32_t ring_head;       /* Written only by consumer */
    _Atomic uint32_t ring_tail;       /* Written only by U65 producer */
    uint32_t ring_dropped;

    uint32_t next_serial;
    uint32_t cur_serial;
    uint32_t cur_start_ds;
    uint32_t cur_total_s;
    uint32_t last_exp_s;      /* Saved exposure duration for following LENR countdown */
    uint32_t target_s;        /* Optional Bulb/Time user reminder */
    uint8_t  cur_mode;        /* Le720Mode */
    uint8_t  synth_countdown; /* 1 = bridge synthesizes 4..30s countdown ticks for 2018==0 */
    uint8_t  theme;           /* Le720ThemeId (1=Darkroom, 2=AstroNight) */
    uint8_t  style;           /* Le720StyleId (0=2B Vernier, 1=2C Pure-Black) */
    uint8_t  enabled;         /* User toggle */
    uint8_t  passive_poll;    /* 0 = U65 event-driven, 1 = +0U passive polling fallback */
    uint8_t  pool0_held;      /* 1 = P0_LONGEXP currently owned */
    uint8_t  clear_pending;
    uint8_t  screen_dirty;    /* 1 = pixels currently visible on OpenVG OSD */
    uint8_t  phase;           /* LeBridgePhase */
    uint8_t  dirty_surface;
    uint64_t dirty_ctx;

    /* Telemetry counters for deterministic testing */
    uint32_t frames_drawn;
    uint32_t clears_emitted;
    uint32_t rejected_short_shots;
    uint32_t pool0_denied;
    uint32_t drain_count;
} LeZ5iiBridge;

/* Decode Nikon Z5II C 1.20 prop 0x07000205 raw shutter code to deciseconds.
 * Verified against 0x43F8A0D0 LUT: 0=1.0s, -24=2.0s, -48=4.0s, ..., -120=30.0s.
 * Returns 0 for any shutter faster than 2.0s (raw > -24). */
uint32_t le_z5ii_shutter_raw_to_ds(int32_t raw_07000205);

/* Initialize bridge (allocates 0 B until a qualifying long exposure starts). */
int le_z5ii_bridge_init(LeZ5iiBridge *b, const LeZ5iiPlatformOps *ops,
                        Le720ThemeId theme, Le720StyleId style);

/* Configure user options (enable/disable, theme, style, Bulb/Time target_s, passive mode). */
void le_z5ii_bridge_configure(LeZ5iiBridge *b, bool enabled, Le720ThemeId theme,
                              Le720StyleId style, uint32_t target_s, bool passive_poll);

/* Producer hook called from U65 0x40418668 AFTER 0x403E9F38 succeeds.
 * Non-consuming, lock-free, zero alloc, zero OpenVG calls. Returns true if queued. */
bool le_z5ii_on_u65_event(LeZ5iiBridge *b, const uint8_t msg[20],
                          const LeZ5iiLiveState *snap);

/* Consumer tick called from GUI/supervisor context (10/30/60 Hz).
 * Returns Le720Action (HIDDEN / DRAW / ERASE). */
int le_z5ii_bridge_tick(LeZ5iiBridge *b, const LeZ5iiLiveState *live,
                        Le720CmdList *opt_last_cmds);

/* Immediate safe detach & zero-leak drain (card eject / abort / Safe Mode / standby).
 * Erases only on a matching live surface. Independently
 * releases 403,200 B double-buffer to 0 B residual, and unlocks P0_LONGEXP. */
void le_z5ii_bridge_drain(LeZ5iiBridge *b, const LeZ5iiLiveState *live);

#endif /* KONESTRA_LONGEXP_Z5II_BRIDGE_H */
