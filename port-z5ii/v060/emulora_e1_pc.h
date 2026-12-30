/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 *
 * Konestra Z5II v0.6.0 — E1 Dedicated Picture Control Entry ("Emulora 胶片模拟")
 * Target: Nikon Z5II C 1.20 (C 1.20 ROM verified)
 *
 * Architecture:
 *   - Repurposes Creative #2 Morning (lid=0x0C, raw=0x09, type=0x0802, ctrl=0x2B4F/0x2EFD)
 *     in RAM descriptors ONLY (zero ROM/VNVM enum corruption):
 *       * Photo 0x53 (53 rows, desc=0xA028D1950): row 13 -> index 3 (right after Neutral row 2)
 *       * Video 0x132 (54 rows, desc=0xA028C43E0): row 14 -> index 4 (right after Neutral row 3)
 *       * i-menu / PC panel / Dial Q (0xA02832270 photo, 0xA028325B0 video, 49 entries):
 *         lid=0x0C -> index 3 (right after Neutral index 2), exempted from UX_HIDE
 *       * RAW 0x330 (hardcoded cmp #50 at 0x40560A44): strictly UNTOUCHED
 *   - Stock Neutral (lid=0x02, raw=0x02, type=0x03C2) is 100% UNTOUCHED across
 *     LiveView, Still JPEG, Video, and NEF.
 *   - +1U U263 (0x4107F158 get_still_pc_rec, 0x4107F364 get_video_pc_rec):
 *     When *out_lid == 0x0C and Emulora is armed, rewrites the 0x158-byte output
 *     record copy in-place to pure Stock Neutral and publishes a lock-free tag
 *     for downstream U228 MIPU .2A overlay (LiveView 0x40E4F490 + Still 0x40E4D89C
 *     + Init 0x40E4F348, all inside ALREADY-TOUCHED U228 = +0U).
 *   - Safe card-eject / reboot: NVM 07000526 holds 0x09 (built-in Morning), a 100%
 *     valid Nikon Picture Control enum. Hot-eject defers teardown until LiveView
 *     root 1590, restores all RAM descriptors/Q/callbacks, clears U263/U228 slots.
 */
#ifndef KONESTRA_EMULORA_E1_PC_H
#define KONESTRA_EMULORA_E1_PC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

/* Verified Z5II C 1.20 Picture Control constants (C 1.20 ROM) */
#define EM_E1_LID_NEUTRAL          0x02u
#define EM_E1_RAW_NEUTRAL          0x02u
#define EM_E1_TYPE_NEUTRAL         0x03C2u
#define EM_E1_DESC_NEUTRAL_VA      0x43F728E0ULL
#define EM_E1_PARAMS_NEUTRAL_VA    0x43F728FCULL
#define EM_E1_PARAMS_BYTES         80u

#define EM_E1_LID_MORNING          0x0Cu
#define EM_E1_RAW_MORNING          0x09u
#define EM_E1_TYPE_MORNING         0x0802u
#define EM_E1_DESC_MORNING_VA      0x43F73050ULL
#define EM_E1_TID_MORNING          0x0552u
#define EM_E1_ICON_053_MORNING     0x11F9u
#define EM_E1_ICON_IMENU_LO        0x08FBu
#define EM_E1_ICON_IMENU_HI        0x08FCu

#define EM_E1_CTRL_PHOTO_AUTO      0x2AD3u
#define EM_E1_CTRL_PHOTO_NEUTRAL   0x29A1u
#define EM_E1_CTRL_PHOTO_CREA_HDR  0x2B4Du
#define EM_E1_CTRL_PHOTO_MORNING   0x2B4Fu

#define EM_E1_CTRL_VIDEO_SAME      0x2D78u
#define EM_E1_CTRL_VIDEO_NEUTRAL   0x2D7Au
#define EM_E1_CTRL_VIDEO_CREA_HDR  0x2EFBu
#define EM_E1_CTRL_VIDEO_MORNING   0x2EFDu

/* P0-verified 0x158-byte Picture Control record layout (0x4107FABC) */
#define EM_E1_PC_REC_BYTES         0x158u
#define EM_E1_PC_OFF_NAME          0x000u /* 20 B ASCII */
#define EM_E1_PC_OFF_MODE          0x014u /* 1 B */
#define EM_E1_PC_OFF_PARAMS0       0x020u /* 80 B active params (F+0x3F0) */
#define EM_E1_PC_OFF_PARAMS1       0x070u /* 80 B */
#define EM_E1_PC_OFF_PARAMS2       0x0C0u /* 80 B */
#define EM_E1_PC_OFF_TYPE          0x110u /* uint16 (F+0x4E0) */
#define EM_E1_PC_OFF_DESC          0x118u /* uint64 (F+0x4E8) */
#define EM_E1_PC_OFF_CURVE         0x120u /* uint64 (F+0x4F0) */
#define EM_E1_PC_OFF_IS_CLOUD      0x128u /* uint32 */
#define EM_E1_PC_OFF_CLOUD_META    0x12Cu /* 44 B */

/* P0-verified Z5II C 1.20 hook & scene addresses */
#define EM_E1_VA_GET_STILL_PC_REC  0x4107F158ULL /* U263, pre-image 0xA9BE53F5 */
#define EM_E1_VA_GET_VIDEO_PC_REC  0x4107F364ULL /* U263, pre-image 0xA9BE53F5 */
#define EM_E1_VA_LV_MIPU_PACK      0x40E4F490ULL /* U228, existing 67_ site */
#define EM_E1_VA_STILL_MIPU_PACK   0x40E4D89CULL /* U228, pre-image 0x94000155 */
#define EM_E1_VA_INIT_MIPU_PACK    0x40E4F348ULL /* U228, pre-image 0x97FFFAAA */
#define EM_E1_VA_STILL_LID_GLOBAL  0x0A0298CF10ULL
#define EM_E1_VA_VIDEO_LID_GLOBAL  0x0A0298CF14ULL
#define EM_E1_VA_PHOTO_053_PAGE    0x0A028FBEE0ULL
#define EM_E1_VA_PHOTO_053_DESC    0x0A028D1950ULL
#define EM_E1_VA_PHOTO_053_ROWS    0x43C98F98ULL
#define EM_E1_VA_PHOTO_053_EVENTS  0x43C998B8ULL
#define EM_E1_VA_VIDEO_132_PAGE    0x0A02901280ULL
#define EM_E1_VA_VIDEO_132_DESC    0x0A028C43E0ULL
#define EM_E1_VA_VIDEO_132_ROWS    0x43AA50D0ULL
#define EM_E1_VA_Q_PHOTO           0x0A02832270ULL
#define EM_E1_VA_Q_VIDEO           0x0A028325B0ULL
#define EM_E1_VA_COMMIT_LID_FN     0x404076F4ULL
#define EM_E1_VA_LEAVE_053_CB      0x405FAA10ULL

/* Control page slots in 0x401FF000 (disjoint from 67_ 0x680..0x7D4) */
#define EM_V60_CTRL_SLOT_E1_PC_REC    0x7E0u
#define EM_V60_CTRL_SLOT_E1_STILL_2A  0x7E8u

/* Native page / event constants */
#define EM_E1_SCENE_053_ROWS       53u
#define EM_E1_SCENE_132_ROWS       54u
#define EM_E1_Q_COUNT              49u
#define EM_E1_PAGE_053             0x0053u
#define EM_E1_PAGE_ZUI_HELLO       1588u
#define EM_E1_PAGE_ROOT_LV         1590u
#define EM_E1_EV_RIGHT_KEY         0x02B2u
#define EM_E1_EV_RIGHT_ALT         0x02CBu
#define EM_E1_EV_OK_KEY            0x02B7u
#define EM_E1_EV_OK_COMMIT         0x02DAu
#define EM_E1_TAG_SLOTS            8u

/* 44-byte native Nikon menu row descriptor */
typedef struct {
    uint32_t word[11];
} EmNativeRow44;
_Static_assert(sizeof(EmNativeRow44) == 44u, "Nikon 44-byte row descriptor");

/* 16-byte Q entry in 0xA02832270 / 0xA028325B0 */
typedef struct {
    uint32_t ctrl;
    uint32_t lid;
    uint16_t flags;
    uint8_t  avail;
    uint8_t  visible;
    uint32_t reserved;
} EmQEntry16;
_Static_assert(sizeof(EmQEntry16) == 16u, "Nikon 16-byte Q entry");

/* 24-byte Nikon event entry in 0x43D10D30 */
typedef struct {
    uint32_t ev_id;
    uint32_t flag;
    uint64_t fn;
    uint32_t dst;
    uint32_t flag2;
} EmEventEntry24;
_Static_assert(sizeof(EmEventEntry24) == 24u, "Nikon 24-byte event entry");

/* Lock-free tag ring connecting U263 output records to downstream U228 MIPU pack */
typedef struct {
    _Atomic uint64_t rec_va;
    _Atomic uint32_t gen;
    _Atomic uint32_t is_video;
} EmE1TagSlot;

typedef struct {
    _Atomic uint32_t armed;          /* 1 = Emulora dedicated PC active */
    _Atomic uint32_t retired;        /* 1 = Hot-eject / Safe Mode teardown done */
    _Atomic uint32_t u137_font_ok;   /* 1 = U137 Slot 1 mounted (supports '胶') */
    _Atomic uint32_t hide_creative;  /* 1 = UX_HIDE enabled (exempts lid=0x0C) */
    _Atomic uint32_t gen_counter;
    _Atomic uint32_t still_rewrites;
    _Atomic uint32_t video_rewrites;
    _Atomic uint32_t neutral_passes; /* Counts stock Neutral left 100% untouched */
    _Atomic uint32_t mipu_still_hits;
    _Atomic uint32_t mipu_lv_hits;

    uint8_t neutral_params_80[EM_E1_PARAMS_BYTES];
    uint8_t neutral_params_loaded;
    uint8_t active_stock_name[48];

    /* RAM reordered copies (zero modification to ROM) */
    EmNativeRow44 photo_rows[EM_E1_SCENE_053_ROWS];
    EmNativeRow44 video_rows[EM_E1_SCENE_132_ROWS];
    EmQEntry16    q_photo_backup[EM_E1_Q_COUNT];
    EmQEntry16    q_video_backup[EM_E1_Q_COUNT];
    uint8_t       q_backed_up;

    /* Lock-free tag ring for U263 -> U228 correlation */
    EmE1TagSlot   tags[EM_E1_TAG_SLOTS];
} EmE1Context;

/* Initialize E1 context with locked 80 B Neutral parameter baseline from P0 0x43F728FC */
bool em_e1_init(EmE1Context *ctx, const uint8_t neutral_params_80[EM_E1_PARAMS_BYTES]);

/* Build RAM reordered Photo 0x53 (row 13 -> index 3) and Video 0x132 (row 14 -> index 4)
 * strictly preserving Neutral at index 2 (photo) / index 3 (video) and row 0 Auto/Same. */
bool em_e1_reorder_photo_053(EmE1Context *ctx, const EmNativeRow44 src[EM_E1_SCENE_053_ROWS]);
bool em_e1_reorder_video_132(EmE1Context *ctx, const EmNativeRow44 src[EM_E1_SCENE_132_ROWS]);

/* Reorder Q table (0xA02832270 / 0xA028325B0) in-place: lid=0x0C -> index 3 (after Neutral),
 * saving canonical backup for clean hot-eject restore. */
bool em_e1_reorder_q(EmE1Context *ctx, EmQEntry16 q_table[EM_E1_Q_COUNT],
                     bool is_video, bool apply_ux_hide);

/* Patch row-3 event table copy so Right (0x2B2/0x2CB) and OK (0x2B7/0x2DA) jump to
 * SLOT(ZUI_HELLO) (1588) via pre_entry_fn, returning cleanly to 0x53 on Back/Left. */
bool em_e1_patch_row3_events(EmEventEntry24 *dst_events, const EmEventEntry24 *src_events,
                             size_t count, uint64_t pre_entry_fn);

/* U263 post-copy hook (0x4107F158 Still/LV & 0x4107F364 Video):
 *   - If *out_lid == 0x0C and armed: rewrites out_rec to 100% pure Stock Neutral
 *     and publishes a lock-free tag so U228 overlays .2A ONLY on Emulora.
 *   - If *out_lid == 0x02 (Neutral) or any other PC: leaves out_rec 100% untouched! */
bool em_e1_on_u263_pc_rec(EmE1Context *ctx, const uint32_t *out_lid,
                          uint8_t out_rec[EM_E1_PC_REC_BYTES],
                          uint64_t out_rec_va, bool is_video);

/* U228 MIPU pack query (called by LV 0x40E4F490 & Still 0x40E4D89C & Init 0x40E4F348):
 * Returns true ONLY if the PC record at rec_va was tagged by U263 as Emulora slot 0x0C
 * AND its type/desc match pure Neutral baseline. Never matches stock Neutral (lid=0x02)! */
bool em_e1_u228_should_apply_2a(EmE1Context *ctx, uint64_t rec_va,
                                const uint8_t rec_bytes[EM_E1_PC_REC_BYTES],
                                bool is_still_mipu);

/* Dynamic label for m1_text (U51) on tid=0x0552:
 * Uses "Emulora 胶片模拟" when U137 Slot 1 is mounted, or 100%-stock-F2-safe
 * "Emulora 模拟" when U137 is absent (zero tofu squares). Returns NULL when disarmed
 * so stock "Morning" resumes immediately. */
const char *em_e1_text_override(const EmE1Context *ctx, uint32_t tid, bool zh);

/* Hot-eject / Safe Mode teardown:
 * Returns false (deferring teardown) if current_page is 0x53, 0x132, ZUI_HELLO (1588),
 * or pc_panel_state == 1. When dormant at LiveView root 1590, restores Q tables, clears
 * tags, disarms text/icon/U263/U228 overrides, and leaves NVM 07000526=0x09 valid! */
bool em_e1_safe_teardown(EmE1Context *ctx, uint32_t current_page, uint32_t pc_panel_state,
                         EmQEntry16 *q_photo, EmQEntry16 *q_video);

/* Verify cold-reboot safety without SD / SAFE.FLG: returns true iff persisted raw PC enum
 * is a 100% legal built-in Nikon Picture Control enum (0x09 Morning or 0x02 Neutral). */
bool em_e1_nvm_enum_is_stock_safe(uint32_t nvm_07000526_raw);

#endif /* KONESTRA_EMULORA_E1_PC_H */
