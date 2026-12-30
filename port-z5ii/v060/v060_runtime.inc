/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — Unified Runtime Orchestrator (included inside v050/runtime.inc).
 *
 * Unifies:
 *   - R274 Emulora Complete: E1 (U263+U228), E2 (U231+U245, P0_EMULORA_POST), E3 (+0U WAV)
 *   - R275 Community Unlocks: F1 (USB-C), F2 (Focus Box Color), F3A (No DX Crop),
 *                             F3B (HL Metering +-2 EV), F4 (Fn1+Fn2 -> Fn3), UX.CFG v2
 *   - R276 Viewfinder UX & Wave 2: DU1 Focal HUD + DU1 4-Mode Guides + 67_ Batt HUD,
 *                                  LongExp 720x280 Bridge (U65, P0_LONGEXP),
 *                                  Native 9-Grid (U71+U82, U83=0),
 *                                  120-Glyph U137 Slot 1 Font Pack (48 KiB post-AF pool)
 *
 * Hard safety invariants:
 *   - All unlocks default OFF (0); all config writes strictly require battery > 10% (floor=11).
 *   - Zero VNVM writes, zero DU0 (0x15480000) writes, zero dc ivac instructions.
 *   - Pool 0 mutual exclusion across P0_SWAP / P0_WIRELESS / P0_EMULORA_POST / P0_LONGEXP.
 *   - Clean standby pause/rearm & hot-eject teardown restoring every slot and RAM descriptor.
 */
#ifdef Z5_V060

#include "../v060/v060_runtime.h"
#include "../v060/emulora_e1_pc.h"
#include "../v060/emulora_e2_post.h"
#include "../v060/emulora_e3_audio.h"
#include "../v060/usb_c_unlock.h"
#include "../v060/focus_box_color.h"
#include "../v060/dx_fx_unlock.h"
#include "../v060/hl_metering.h"
#include "../v060/fn3_combo.h"
#include "../v060/vf_du1_coordinator.h"
#include "../v060/longexp_z5ii_bridge.h"
#include "../v060/grid_9_u82.h"
#include "../v060/font_slot1_v060.h"

typedef struct {
    UxUnlocksCfg       unlocks_cfg;
    V060ExtraCfg       extra_cfg;
    UnlocksRuntimeGate gate;
    V060Grid9Dispatch  grid9_dispatch;

    UsbCUnlockCtx      usb;
    FocusBoxColorCtx   fbox;
    HlMeteringCtx      hl;
    Fn3ComboCtx        fn3;

    EmE1Context        e1;
    EmE2Config         e2_cfg;
    EmE3AudioEngine    e3;

    VfDu1CoordState    du1;
    LeZ5iiBridge       le_bridge;
    Grid9State         grid9;

    void              *font_raw_alloc;
    FontV060Pool      *font_pool;

    _Atomic uint32_t   initialized;
    _Atomic uint32_t   font_online;
    _Atomic uint32_t   e2_cap_seen;
    _Atomic uint32_t   e2_post_calls;
    _Atomic uint32_t   u65_events;
    _Atomic uint32_t   last_rel_mode;
} V060Runtime;

static V060Runtime v60;

/* 0.5 EV menu index [0..8] <-> signed sixths of EV [-12..+12] */
static const int8_t k_v60_hl_table[9] = { 0, 3, 6, 9, 12, -12, -9, -6, -3 };

uint8_t v060_hl_sixths_to_idx(int8_t sixths) {
    for (uint8_t i = 0u; i < 9u; i++) {
        if (k_v60_hl_table[i] == sixths) return i;
    }
    return 0u;
}

int8_t v060_hl_idx_to_sixths(uint8_t idx) {
    return idx < 9u ? k_v60_hl_table[idx] : 0;
}

static void v060_extra_defaults(V060ExtraCfg *c) {
    memset(c, 0, sizeof *c);
    c->magic   = V060_EXTRA_MAGIC;
    c->version = V060_EXTRA_VERSION;
}

static bool v060_extra_valid(const V060ExtraCfg *c) {
    return c && c->magic == V060_EXTRA_MAGIC && c->version == V060_EXTRA_VERSION &&
           c->pc_entry <= 2u && c->halation <= 3u && c->grain <= 3u &&
           c->date_style <= 2u && c->wav_mode <= 2u && c->guides <= 4u &&
           c->grid9 <= 1u && c->longexp <= 4u;
}

static bool v060_e1_is_armed(void) {
    return atomic_load(&v60.initialized) &&
           atomic_load_explicit(&v60.e1.armed, memory_order_acquire) != 0u;
}

static UxUnlocksCfg v60_pending_unlocks;
static V060ExtraCfg v60_pending_extra;

static void v060_cfg_restore_all(unsigned *mode_io) {
    uint8_t raw[32];
    unsigned n = 0u;
    char ux_path[] = "A:\\FENESTRA\\UX.CFG";
    ux_path[0] = z5_drive;
    if (ticket() && !load(NULL, guard, ux_path, raw, sizeof raw, &n) && n >= 16u) {
        UxUnlocksCfg tmp;
        if (unlocks_cfg_decode(raw, n, &tmp)) {
            v60.unlocks_cfg = tmp;
            *mode_io = tmp.legacy_v052_mode & UX_ALL;
        }
    }
    char ex_path[] = "A:\\FENESTRA\\V060.CFG";
    ex_path[0] = z5_drive;
    V060ExtraCfg ex;
    n = 0u;
    if (ticket() && !load(NULL, guard, ex_path, (uint8_t *)&ex, sizeof ex, &n) &&
        n == sizeof ex && v060_extra_valid(&ex) &&
        ex.crc32 == unlocks_crc32(&ex, sizeof ex - 4u)) {
        v60.extra_cfg = ex;
    }
}

static int v060_cfg_step_action(unsigned action, unsigned *mode_io, EmuOptions *v_io) {
    v60_pending_unlocks = v60.unlocks_cfg;
    v60_pending_extra   = v60.extra_cfg;

    /* Return: 0 = save UX.CFG v2, 1 = save EMULORA.CFG, 2 = save V060.CFG */
    switch (action) {
    case UX_ACT_KEYS:
    case UX_ACT_BATT_HUD:
    case UX_ACT_FOCAL_HUD:
        *mode_io = ux_next(*mode_io, action);
        v60_pending_unlocks.legacy_v052_mode = *mode_io;
        return 0;
    case UX_ACT_USBC:
        v60_pending_unlocks.usb_c_unlock ^= 1u;
        return 0;
    case UX_ACT_NO_DX:
        v60_pending_unlocks.disable_auto_dx ^= 1u;
        return 0;
    case UX_ACT_FOCUSBOX:
        v60_pending_unlocks.focus_box_color =
            (uint8_t)((v60_pending_unlocks.focus_box_color + 1u) % F2_AF_COLOR_COUNT);
        v60_pending_unlocks.focus_box_border = 1u;
        return 0;
    case UX_ACT_HL_METER: {
        uint8_t idx = (uint8_t)((v060_hl_sixths_to_idx(v60_pending_unlocks.hl_extra_sixths) + 1u) % 9u);
        v60_pending_unlocks.hl_extra_sixths = v060_hl_idx_to_sixths(idx);
        return 0;
    }
    case UX_ACT_FN3:
        v60_pending_unlocks.fn3_action =
            v60_pending_unlocks.fn3_action ? (uint8_t)FN3_ACTION_OFF : (uint8_t)FN3_ACTION_EMULORA_PREVIEW;
        return 0;

    case UX_ACT_HIDE:
    case UX_ACT_PREVIEW:
        *mode_io = ux_next(*mode_io, action);
        return 1;
    case UX_ACT_RECIPE:
        if (em.count) v_io->index = (v_io->index + 1u) % em.count;
        return 1;
    case UX_ACT_STRENGTH:
        v_io->step = (v_io->step + 1u) % 6u;
        return 1;
    case UX_ACT_TONE:
        v_io->tone = (v_io->tone + 1u) % 4u;
        return 1;
    case UX_ACT_WARMTH:
        v_io->warmth = (v_io->warmth + 1u) % 5u;
        return 1;
    case UX_ACT_BIND:
        v_io->bind ^= 1u;
        return 1;

    case UX_ACT_PC_ENTRY:
        v60_pending_extra.pc_entry = (uint8_t)((v60_pending_extra.pc_entry + 1u) % 3u);
        v_io->bind = (v60_pending_extra.pc_entry == 1u) ? 1u : 0u;
        return 2;
    case UX_ACT_HALATION:
        v60_pending_extra.halation = (uint8_t)((v60_pending_extra.halation + 1u) % 4u);
        return 2;
    case UX_ACT_GRAIN:
        v60_pending_extra.grain = (uint8_t)((v60_pending_extra.grain + 1u) % 4u);
        return 2;
    case UX_ACT_DATE:
        v60_pending_extra.date_style = (uint8_t)((v60_pending_extra.date_style + 1u) % 3u);
        return 2;
    case UX_ACT_WAV:
        v60_pending_extra.wav_mode = (uint8_t)((v60_pending_extra.wav_mode + 1u) % 3u);
        return 2;
    case UX_ACT_GUIDES:
        v60_pending_extra.guides = (uint8_t)((v60_pending_extra.guides + 1u) % 5u);
        return 2;
    case UX_ACT_GRID9:
        v60_pending_extra.grid9 ^= 1u;
        return 2;
    case UX_ACT_LONGEXP:
        v60_pending_extra.longexp = (uint8_t)((v60_pending_extra.longexp + 1u) % 5u);
        return 2;
    default:
        return 0;
    }
}

static bool v060_cfg_save_ux2(unsigned mode, bool *committed) {
    uint8_t buf[32];
    v60_pending_unlocks.legacy_v052_mode = mode & UX_ALL;
    if (unlocks_cfg_encode(&v60_pending_unlocks, buf, sizeof buf) != 32u) return false;
    bool ok = ux_atomic_save("A:\\FENESTRA\\UX.CFG", "A:\\FENESTRA\\UX.TMP", 18u, buf, 32u, committed);
    if (*committed) v60.unlocks_cfg = v60_pending_unlocks;
    return ok;
}

static bool v060_cfg_save_extra(bool *committed) {
    v60_pending_extra.magic   = V060_EXTRA_MAGIC;
    v60_pending_extra.version = V060_EXTRA_VERSION;
    v60_pending_extra.crc32   = unlocks_crc32(&v60_pending_extra, sizeof v60_pending_extra - 4u);
    bool ok = ux_atomic_save("A:\\FENESTRA\\V060.CFG", "A:\\FENESTRA\\V060.TMP", 20u,
                             (const uint8_t *)&v60_pending_extra, sizeof v60_pending_extra, committed);
    if (*committed) v60.extra_cfg = v60_pending_extra;
    return ok;
}

const UxUnlocksCfg *v060_unlocks_cfg(void) { return &v60.unlocks_cfg; }
const V060ExtraCfg *v060_extra_cfg(void)   { return &v60.extra_cfg; }
bool v060_font_online(void)                { return atomic_load(&v60.font_online) != 0u; }
uint32_t v060_font_mounts(void)            { return font_v060_mount_count(); }

const char *v060_e1_text_for_tid(uint32_t tid, bool zh) {
    if (!atomic_load(&v60.initialized)) return NULL;
    return em_e1_text_override(&v60.e1, tid, zh);
}

bool v060_e1_text_utf16(int32_t language, int32_t id, const uint16_t **p, uint32_t *n) {
    static const uint16_t k_zh_u137[] = u"Emulora 胶片模拟";
    static const uint16_t k_zh_f2[]   = u"Emulora 模拟";
    static const uint16_t k_en[]      = u"Emulora Film";
    if (id != (int32_t)EM_E1_TID_MORNING || !atomic_load(&v60.initialized)) return false;
    if (atomic_load_explicit(&v60.e1.retired, memory_order_acquire) ||
        !atomic_load_explicit(&v60.e1.armed, memory_order_acquire)) return false;
    if (language == 8) {
        if (atomic_load_explicit(&v60.e1.u137_font_ok, memory_order_acquire)) {
            if (p) *p = k_zh_u137;
            if (n) *n = (uint32_t)(sizeof(k_zh_u137) - 2u);
        } else {
            if (p) *p = k_zh_f2;
            if (n) *n = (uint32_t)(sizeof(k_zh_f2) - 2u);
        }
    } else {
        if (p) *p = k_en;
        if (n) *n = (uint32_t)(sizeof(k_en) - 2u);
    }
    return true;
}

/* ---------------------------------------------------------------------------
 * Trampoline C wrappers (called from U31 low v060_trampolines.S)
 * --------------------------------------------------------------------------- */
static uint32_t v060_stock_usb_mode(void)     { return FN(0x4073A684, uint32_t (*)(void))(); }
static uint32_t v060_stock_is_ptp_host(void)  { return FN(0x4073A6E4, uint32_t (*)(void))(); }
static uint32_t v060_stock_is_usb_conn(void)  { return FN(0x404052D0, uint32_t (*)(void))(); }
static uint32_t v060_stock_movie_usb(void)    { return FN(0x40D555AC, uint32_t (*)(void))(); }
static void v060_stock_draw_rect(uint32_t screen, uint32_t kind, void *fb,
                                 const F2ScreenDims *dims, const F2BoxRect *rect,
                                 uint32_t color_enum) {
    FN(0x403FDFA8, void (*)(uint32_t, uint32_t, void *, const F2ScreenDims *,
                            const F2BoxRect *, uint32_t))(screen, kind, fb, dims, rect, color_enum);
}
static uint32_t v060_stock_hl_rescale(int32_t unit, HlFraction *frac) {
    return FN(0x40C7897C, uint32_t (*)(int32_t, HlFraction *))(unit, frac);
}

static uint32_t v060_tramp_usb_pb_ok(void)   { return usb_c_hook_pb_ok(&v60.usb); }
static uint32_t v060_tramp_usb_subview(void) { return usb_c_hook_subview_connected(&v60.usb); }
static uint32_t v060_tramp_usb_movie(void)   { return usb_c_hook_movie_rec_usb_mode(&v60.usb); }
static void v060_tramp_f2_draw_bar(uint32_t screen, uint32_t kind, void *fb,
                                   const F2ScreenDims *dims, const F2BoxRect *rect,
                                   uint32_t color_enum) {
    focus_box_hook_draw_bar(&v60.fbox, screen, kind, fb, dims, rect, color_enum);
}
static uint32_t v060_tramp_hl_prog(int32_t unit, HlFraction *frac, uint32_t metering_mode) {
    return hl_hook_program(&v60.hl, unit, frac, metering_mode);
}
static uint32_t v060_tramp_hl_direct(int32_t unit, HlFraction *frac) {
    return hl_hook_direct(&v60.hl, unit, frac);
}
static const uint8_t *v060_tramp_fn3_filter(const uint8_t *in, uint8_t *copy) {
    return fn3_combo_filter_report(&v60.fn3, in, copy);
}

/* E1 U263 & U228 wrappers */
static uint32_t v060_e1_pc_rec_hook(uint32_t *out_lid, uint8_t *out_rec,
                                    uint32_t is_video, uint32_t stock_rc) {
    if (out_lid && out_rec && ux_live()) {
        (void)em_e1_on_u263_pc_rec(&v60.e1, out_lid, out_rec,
                                   (uint64_t)(uintptr_t)out_rec, is_video != 0u);
    }
    return stock_rc;
}

static void v060_e1_mipu_hook(uintptr_t param_x0, uintptr_t y_x1, uint32_t site) {
    (void)y_x1;
    if (!param_x0 || !ux_live()) return;
    if (ux_readable(param_x0, EM_E1_PC_REC_BYTES)) {
        (void)em_e1_u228_should_apply_2a(&v60.e1, (uint64_t)param_x0,
                                         (const uint8_t *)param_x0, site == 1u);
    }
}

/* E2 U231 & U245 wrappers (strict single-shot main-JPG only; zero RAW mutation) */
static void v060_e2_gate_hook(uintptr_t a0, uintptr_t a1, uint32_t site) {
    (void)a1;
    if (site == 0u) {
        (void)z5_add(&v60.e2_cap_seen, 1u);
    } else if (site == 1u) {
        atomic_store(&v60.last_rel_mode, (uint32_t)a0);
    }
}

static void v060_e2_post_hook(uintptr_t a0, uintptr_t a1, uintptr_t req, uint32_t site) {
    (void)a0; (void)a1; (void)req;
    if (site == 0u) {
        (void)z5_add(&v60.e2_post_calls, 1u);
    }
}

/* Wave 2 Grid9 U71 & U82 wrappers (U83 = 0) */
static uint32_t v060_g9_u71_prop(uint32_t prop_id) {
    uint32_t stock = FN(0x403F8D44, uint32_t (*)(uint32_t))(prop_id);
    return grid9_hook_u71_prop_read(&v60.grid9, prop_id, stock);
}

static void v060_g9_u82_psum(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    FN(0x40392D14, void (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t))(a0, a1, a2, a3);
}

static void v060_g9_u82_vsum(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    FN(0x40392D14, void (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t))(a0, a1, a2, a3);
}

static uint32_t v060_g9_u82_prev(void *menu, void *widget) {
    (void)menu; (void)widget;
    return 0u; /* Stock lookup handles values 0..8 once descriptors are RAM-published */
}

static uint32_t v060_g9_u82_title(void *menu, uint32_t wid) {
    (void)menu; (void)wid;
    return 0u;
}

/* Wave 2 LongExp U65 non-consuming observer (zero alloc, zero OpenVG) */
static void v060_u65_observer(const uint8_t *msg_ptr) {
    if (!msg_ptr || !ux_live() || v60.extra_cfg.longexp == 0u) return;
    if (!ux_ddr((uintptr_t)msg_ptr, 20u)) return;
    LeZ5iiLiveState snap;
    memset(&snap, 0, sizeof snap);
    snap.now_ds       = (uint32_t)(now_ms() / 100u);
    snap.type2018     = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_TYPE2018;
    snap.shutter_raw  = *(const volatile int32_t  *)(uintptr_t)LE_Z5II_RAM_SHUTTER_RAW;
    snap.init20c2     = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_INIT20C2;
    snap.left24ce     = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_LEFT24CE;
    snap.lenr_en_0529 = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_LENR_EN;
    snap.cap_state    = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_CAP_STATE;
    if (le_z5ii_on_u65_event(&v60.le_bridge, msg_ptr, &snap)) {
        (void)z5_add(&v60.u65_events, 1u);
    }
}

/* LongExp platform callbacks wired to Pool 0 arbiter + real 0x402F3AF4 / 0x4044ECD8 */
static bool v060_le_p0_acquire(void *ctx, uint32_t min_free_bytes) {
    (void)ctx;
    unsigned rem = z5_pool_remaining();
    if (rem < min_free_bytes) return false;
    return pool0_longexp_begin(&pool0, rem);
}
static void v060_le_p0_release(void *ctx) {
    (void)ctx;
    (void)pool0_longexp_end(&pool0);
}
static void *v060_le_p0_alloc(size_t bytes, void *ctx) {
    (void)ctx;
    if (z5_pool_remaining() <= P0_FLOOR + (unsigned)bytes + P0_RESERVE) return NULL;
    return FN(Z5_POOL_ALLOC, void *(*)(unsigned, unsigned))((unsigned)bytes, 0u);
}
static void v060_le_p0_free(void *ptr, size_t bytes, void *ctx) {
    (void)bytes; (void)ctx;
    if (ptr) FN(Z5_FREE, void (*)(void *))(ptr);
}
static int v060_le_vg_submit(void *ctx, const Le720VgCmd *cmd) {
    (void)ctx;
    return FN(LE_Z5II_FN_VG_DRAW, int (*)(const Le720VgCmd *))(cmd);
}
static void v060_le_lv_invalidate(void *ctx, uint32_t arg) {
    (void)ctx;
    FN(LE_Z5II_FN_LV_DIRTY, void (*)(uint32_t))(arg);
}

/* Sync live gates & subsystem knobs from v60.unlocks_cfg + v60.extra_cfg */
static void v060_sync_gates(void) {
    v60.unlocks_cfg.legacy_v052_mode = ux_mode();
    unlocks_gate_apply_cfg(&v60.gate, &v60.unlocks_cfg);
    unlocks_gate_set_safe_bypass(&v60.gate, (atomic_load(&settings) & M3_SAFE) != 0u);
    unlocks_gate_set_quiesced(&v60.gate, !ux_live());

    /* E1 dedicated PC arming (pc_entry == 0 = Dedicated) */
    bool e1_on = ux_live() && (ux_mode() & UX_LUT) != 0u && v60.extra_cfg.pc_entry == 0u;
    atomic_store_explicit(&v60.e1.armed, e1_on ? 1u : 0u, memory_order_release);
    atomic_store_explicit(&v60.e1.hide_creative, (ux_mode() & UX_HIDE) ? 1u : 0u, memory_order_release);
    atomic_store_explicit(&v60.e1.u137_font_ok, atomic_load(&v60.font_online), memory_order_release);

    /* E2 physical still post-processing config */
    static const uint8_t k_hal[4] = { 0u, 35u, 65u, 95u };
    static const uint8_t k_grn[4] = { 0u, 25u, 45u, 75u };
    v60.e2_cfg.halation_strength = k_hal[v60.extra_cfg.halation & 3u];
    v60.e2_cfg.grain_strength    = k_grn[v60.extra_cfg.grain & 3u];
    v60.e2_cfg.grain_size        = v60.extra_cfg.grain ? (uint8_t)(v60.extra_cfg.grain - 1u) : 0u;
    v60.e2_cfg.date_style        = v60.extra_cfg.date_style;
    v60.e2_cfg.enabled           = (v60.e2_cfg.halation_strength || v60.e2_cfg.grain_strength ||
                                    v60.e2_cfg.date_style) ? 1u : 0u;

    /* Grid9 dispatch gate */
    v60.grid9.enabled          = v60.extra_cfg.grid9 ? 1u : 0u;
    v60.grid9_dispatch.enabled = (ux_live() && v60.extra_cfg.grid9) ? 1u : 0u;

    /* LongExp bridge configuration */
    uint8_t lm = v60.extra_cfg.longexp;
    if (lm == 0u) {
        le_z5ii_bridge_configure(&v60.le_bridge, false, LE720_THEME_DARKROOM,
                                 LE720_STYLE_VERNIER_2B, 0u, false);
    } else {
        Le720ThemeId th = (lm == 2u || lm == 4u) ? LE720_THEME_ASTRONIGHT : LE720_THEME_DARKROOM;
        Le720StyleId st = (lm >= 3u) ? LE720_STYLE_QUIET_2C : LE720_STYLE_VERNIER_2B;
        le_z5ii_bridge_configure(&v60.le_bridge, true, th, st, 0u, false);
    }
}

/* Arm all v0.6.0 control-page slots (called on boot & standby resume) */
static bool v060_arm_slots(void) {
    if (!v050_arm(PTR(V60_CTRL_UNLOCKS_GATE), (uintptr_t)&v60.gate)) return false;
    if (!v050_arm(PTR(V60_CTRL_GRID9_CB),     (uintptr_t)&v60.grid9_dispatch)) return false;
    if (!v050_arm(PTR(V60_CTRL_LONGEXP_U65),  (uintptr_t)v060_u65_observer)) return false;
    if (!v050_arm(PTR(V60_CTRL_E1_PC_REC),    (uintptr_t)v060_e1_pc_rec_hook)) return false;
    if (!v050_arm(PTR(V60_CTRL_E1_STILL_2A),  (uintptr_t)v060_e1_mipu_hook)) return false;
    if (!v050_arm(PTR(V60_CTRL_E2_POST),      (uintptr_t)v060_e2_post_hook)) return false;
    if (!v050_arm(PTR(V60_CTRL_E2_GATE),      (uintptr_t)v060_e2_gate_hook)) return false;
    if (atomic_load(&v60.font_online)) {
        if (!v050_arm(PTR(V60_CTRL_FONT_U137), (uintptr_t)font_v060_slot1_router)) return false;
    }
    return true;
}

static void v060_disarm_slots(bool include_font) {
    atomic_store(PTR(V60_CTRL_UNLOCKS_GATE), 0);
    atomic_store(PTR(V60_CTRL_GRID9_CB), 0);
    atomic_store(PTR(V60_CTRL_LONGEXP_U65), 0);
    atomic_store(PTR(V60_CTRL_E1_PC_REC), 0);
    atomic_store(PTR(V60_CTRL_E1_STILL_2A), 0);
    atomic_store(PTR(V60_CTRL_E2_POST), 0);
    atomic_store(PTR(V60_CTRL_E2_GATE), 0);
    if (include_font) {
        atomic_store(PTR(V60_CTRL_FONT_U137), 0);
    }
}

/* Boot initialization (called from configure() after slim.live=1) */
static bool v060_boot_init(void) {
    memset(&v60, 0, sizeof v60);
    unlocks_cfg_set_defaults(&v60.unlocks_cfg);
    v060_extra_defaults(&v60.extra_cfg);
    unlocks_gate_init(&v60.gate);

    v60.gate.fn_usb_pb_ok   = (uintptr_t)v060_tramp_usb_pb_ok;
    v60.gate.fn_usb_subview = (uintptr_t)v060_tramp_usb_subview;
    v60.gate.fn_usb_movie   = (uintptr_t)v060_tramp_usb_movie;
    v60.gate.fn_f2_draw_bar = (uintptr_t)v060_tramp_f2_draw_bar;
    v60.gate.fn_hl_program  = (uintptr_t)v060_tramp_hl_prog;
    v60.gate.fn_hl_direct   = (uintptr_t)v060_tramp_hl_direct;
    v60.gate.fn_fn3_filter  = (uintptr_t)v060_tramp_fn3_filter;

    usb_c_unlock_init(&v60.usb, &v60.gate,
                      v060_stock_usb_mode, v060_stock_is_ptp_host,
                      v060_stock_is_usb_conn, v060_stock_movie_usb,
                      (const volatile uint8_t *)(uintptr_t)Z5II_USB_MTP_BUSY_A_VA,
                      (const volatile uint8_t *)(uintptr_t)Z5II_USB_MTP_BUSY_B_VA,
                      (const volatile uint32_t *)(uintptr_t)Z5II_USB_PTP_HOST_FLAG_VA);

    focus_box_init(&v60.fbox, &v60.gate, v060_stock_draw_rect,
                   (uint8_t **)(uintptr_t)0x0A030641B0ULL, Z5II_PAL_BUFFER_COUNT, true);
    hl_metering_init(&v60.hl, &v60.gate, v060_stock_hl_rescale);
    fn3_combo_init(&v60.fn3, &v60.gate);

    /* E1: lock 80 B Stock Neutral baseline directly from C 1.20 ROM 0x43F728FC */
    (void)em_e1_init(&v60.e1, (const uint8_t *)(uintptr_t)EM_E1_PARAMS_NEUTRAL_VA);
    v60.e2_cfg = em_e2_default_config();
    v60.e2_cfg.enabled = 0u; /* Default OFF until user selects halation/grain/date */

    /* Grid9 */
    (void)grid9_init(&v60.grid9);
    v60.grid9.enabled = 0u; /* Default OFF until user enables W_PILL */
    v60.grid9_dispatch = (V060Grid9Dispatch){
        .magic        = V60_GRID9_MAGIC,
        .enabled      = 0u,
        .fn_u71_prop  = (uintptr_t)v060_g9_u71_prop,
        .fn_u82_psum  = (uintptr_t)v060_g9_u82_psum,
        .fn_u82_vsum  = (uintptr_t)v060_g9_u82_vsum,
        .fn_u82_prev  = (uintptr_t)v060_g9_u82_prev,
        .fn_u82_title = (uintptr_t)v060_g9_u82_title,
    };

    /* LongExp 720x280 bridge (0 B allocated until a >=2.0s shot begins) */
    LeZ5iiPlatformOps le_ops = {
        .ctx               = NULL,
        .pool0_try_acquire = v060_le_p0_acquire,
        .pool0_release     = v060_le_p0_release,
        .pool0_alloc       = v060_le_p0_alloc,
        .pool0_free        = v060_le_p0_free,
        .dcache_cvac       = batt_hud_dcache_cvac,
        .vg_submit         = v060_le_vg_submit,
        .lv_invalidate     = v060_le_lv_invalidate,
        .validate_va       = NULL,
    };
    (void)le_z5ii_bridge_init(&v60.le_bridge, &le_ops,
                              LE720_THEME_DARKROOM, LE720_STYLE_VERNIER_2B);

    atomic_store(&v60.initialized, 1u);
    v060_sync_gates();
    return v060_arm_slots();
}

/* Post-initial_slot() dynamic 48 KiB U137 font loader:
 * Runs AFTER cold-boot 1.59 MiB AF staging finishes and frees its staging block,
 * guaranteeing Pool 0 free stays well above P0_FLOOR (7.50 MiB). */
static void v060_boot_mount_font(void) {
    if (!ticket() || atomic_load(&v60.font_online)) return;
    unsigned need_bytes = (unsigned)sizeof(FontV060Pool) + 64u;
    if (z5_pool_remaining() < P0_FLOOR + need_bytes + P0_RESERVE) return;
    if (!m3_lock(true)) return;
    void *raw = FN(Z5_POOL_ALLOC, void *(*)(unsigned, unsigned))(need_bytes, 0u);
    if (!raw) { m3_unlock(true); return; }
    FontV060Pool *pool = (FontV060Pool *)(((uintptr_t)raw + 63u) & ~(uintptr_t)63u);
    char path[] = "A:\\FENESTRA\\FONT_V060.HIF";
    path[0] = z5_drive;
    unsigned got = 0u;
    int rc = load(NULL, guard, path, pool->blob, FONT_V060_PACK_BYTES, &got);
    m3_unlock(true);
    if (rc || got != FONT_V060_PACK_BYTES || !ticket()) {
        FN(Z5_FREE, void (*)(void *))(raw);
        return;
    }
    FontV060Api api = {
        .bind_main    = (FontBindMainFn)(uintptr_t)V60_TRAMP_FONT_STOCK_VA,
        .bind_slot    = (FontBindSlotFn)(uintptr_t)0x4089464CULL,
        .open_face    = (FontOpenFaceFn)(uintptr_t)0x4089511CULL,
        .forget_cache = (FontForgetCacheFn)(uintptr_t)0x4089DA34ULL,
    };
    if (!font_v060_prepare_deferred(pool, &api, pool->blob, got, FONT_V060_APPROVED_MASK)) {
        FN(Z5_FREE, void (*)(void *))(raw);
        return;
    }
    v60.font_raw_alloc = raw;
    v60.font_pool = pool;
    if (v050_arm(PTR(V60_CTRL_FONT_U137), (uintptr_t)font_v060_slot1_router)) {
        atomic_store(&v60.font_online, 1u);
        atomic_store_explicit(&v60.e1.u137_font_ok, 1u, memory_order_release);
    }
}

/* Unified DU1 1 Hz tick (Battery % + Focal Length HUD + 4-Mode Aspect Guides on DU1 0x15484000) */
static bool v060_du1_probe(VfDu1Surface *out, uint32_t *out_dev) {
    if (!batt_hud_du1_clock_on()) return false;
    uint32_t dev = FN(0x403a099c, uint32_t (*)(void))();
    if (dev != VF_DU1_DEV_LCD && dev != VF_DU1_DEV_EVF) return false;
    if (out_dev) *out_dev = dev;

    const uintptr_t du = VF_DU1_MMIO_BASE;
    VfDu1Mmio r;
    r.osd_on   = *(const volatile uint32_t *)(du + VF_DU1_OFF_OSD_ON);
    r.en       = *(const volatile uint32_t *)(du + VF_DU1_OFF_EN);
    r.fmt      = *(const volatile uint32_t *)(du + VF_DU1_OFF_FMT);
    r.bank_sel = *(const volatile uint32_t *)(du + VF_DU1_OFF_BANK_SEL);
    r.size     = *(const volatile uint32_t *)(du + VF_DU1_OFF_SIZE);
    r.ystr     = *(const volatile uint32_t *)(du + VF_DU1_OFF_YSTR);
    r.astr     = *(const volatile uint32_t *)(du + VF_DU1_OFF_ASTR);
    r.alp_lo   = *(const volatile uint32_t *)(du + VF_DU1_OFF_ALP_L);
    r.alp_hi   = *(const volatile uint32_t *)(du + VF_DU1_OFF_ALP_H);
    unsigned bank = (r.bank_sel >> 16) & 3u;
    for (unsigned b = 0u; b < 4u; b++) {
        r.yuv_lo[b] = (b == bank) ? *(const volatile uint32_t *)(du + VF_DU1_OFF_YUV_BASE + b * 8u) : 0u;
        r.yuv_hi[b] = (b == bank) ? *(const volatile uint32_t *)(du + VF_DU1_OFF_YUV_BASE + b * 8u + 4u) : 0u;
    }
    return vf_du1_parse_mmio(&r, out);
}

static void v060_du1_wipe_all(void) {
    if (!v60.du1.batt.mru_count && !v60.du1.focal.mru_count && !v60.du1.guides.mru_count) return;
    VfDu1Surface live;
    bool du1_live = v060_du1_probe(&live, NULL);
    vf_du1_coord_wipe_all(&v60.du1, du1_live, du1_live ? &live : NULL,
                          batt_hud_dcache_civac, batt_hud_dcache_cvac);
}

static void v060_du1_tick_1hz(void) {
    unsigned mode = ux_mode();
    bool batt_on  = (mode & UX_BATT_HUD) != 0u;
    bool focal_on = (mode & UX_FOCAL_HUD) != 0u;
    VfGuidePreset gp = (VfGuidePreset)v60.extra_cfg.guides;
    if (!batt_on && !focal_on && gp == VF_GUIDE_OFF) {
        v060_du1_wipe_all();
        return;
    }
    if (!batt_hud_in_liveview()) {
        v060_du1_wipe_all();
        return;
    }
    VfDu1Surface surf;
    uint32_t dev = 0u;
    if (!v060_du1_probe(&surf, &dev)) {
        v060_du1_wipe_all();
        return;
    }

    VfDu1CoordInput in;
    memset(&in, 0, sizeof in);
    in.in_liveview  = true;
    in.du1_clock_on = true;
    in.active_dev   = dev;
    in.batt_en      = batt_on;
    in.focal_en     = focal_on;
    in.guide_preset = gp;

    if (batt_on) {
        Z5PowerSnapshotV1 snap;
        Z5External ext;
        if (z5_power_read_local(&z5_power_cache, &snap, &ext)) {
            if (ext.known && ext.active) {
                in.batt_external = true;
                in.batt_valid = true;
            } else if (snap.abi == Z5_POWER_ABI && snap.bytes == sizeof snap &&
                       snap.valid == 1 && snap.battery_status == Z5_BATT_OK &&
                       snap.active_slot < (snap.grip_attached == 1 ? 3u : 1u)) {
                const Z5PowerSlotV1 *sl = &snap.slot[snap.active_slot];
                if (sl->valid == 1 && sl->charge_pct <= 100u) {
                    in.batt_pct = sl->charge_pct;
                    in.batt_valid = true;
                }
            }
        }
    }
    if (focal_on) {
        in.lens_raw.lens_kind_2c0c    = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_LENS_KIND;
        in.lens_raw.focal_cur_dm_2c01 = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_FOCAL_CUR_DM;
        in.lens_raw.focal_min_dm_2c07 = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_FOCAL_MIN_DM;
        in.lens_raw.focal_max_dm_2c08 = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_FOCAL_MAX_DM;
        uint32_t slot = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_NONCPU_SLOT;
        in.lens_raw.noncpu_slot_1b33  = slot;
        in.lens_raw.noncpu_fl_dm      = (slot < VF_FOCAL_NONCPU_SLOTS)
            ? *(const volatile uint32_t *)(uintptr_t)(VF_Z5II_RAM_NONCPU_FL_BASE + 4u * slot) : 0u;
    }

    const VfViewportRegs *vp = (const VfViewportRegs *)(uintptr_t)VF_Z5II_VA_VIEWPORT_STRUCT;
    (void)vf_du1_coord_tick(&v60.du1, &in, &surf, vp,
                            batt_hud_dcache_civac, batt_hud_dcache_cvac);
}

/* Supervisor loop tick: consume Fn3 chord mailbox & step LongExp bridge */
static void v060_supervisor_tick(void) {
    if (!atomic_load(&v60.initialized)) return;

    /* 1. Consume Fn1+Fn2 virtual Fn3 shortcut action */
    uint32_t fn3_act = fn3_combo_consume_action(&v60.fn3);
    if (fn3_act == FN3_ACTION_EMULORA_PREVIEW) {
        (void)ux_request(UX_ACT_PREVIEW);
    } else if (fn3_act == FN3_ACTION_FRAME_GUIDES) {
        (void)ux_request(UX_ACT_GUIDES);
    } else if (fn3_act == FN3_ACTION_BATTERY_HUD) {
        (void)ux_request(UX_ACT_BATT_HUD);
    }

    /* 2. Step LongExp 720x280 bridge if enabled or currently active/dirty */
    if (v60.extra_cfg.longexp != 0u || v60.le_bridge.session.timer.active ||
        v60.le_bridge.screen_dirty || v60.le_bridge.pool0_held) {
        LeZ5iiLiveState live;
        memset(&live, 0, sizeof live);
        live.now_ds         = (uint32_t)(now_ms() / 100u);
        live.type2018       = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_TYPE2018;
        live.shutter_raw    = *(const volatile int32_t  *)(uintptr_t)LE_Z5II_RAM_SHUTTER_RAW;
        live.init20c2       = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_INIT20C2;
        live.left24ce       = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_LEFT24CE;
        live.lenr_en_0529   = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_LENR_EN;
        live.cap_state      = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_CAP_STATE;
        live.vg_active      = *(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_VG_ACTIVE;
        live.vg_ctx         = *(const volatile uint64_t *)(uintptr_t)LE_Z5II_RAM_VG_CTX;
        live.gui_active     = *(const volatile uint8_t  *)(uintptr_t)LE_Z5II_RAM_GUI_ACTIVE;
        live.card_present   = owner_live() ? 1u : 0u;
        live.card_ejecting  = !ux_live() ? 1u : 0u;
        live.standby_or_off = (atomic_load(W(0x6a8)) != 0u) ? 1u : 0u;
        live.safe_mode      = (atomic_load(&settings) & M3_SAFE) ? 1u : 0u;
        live.ui_blocked     = !batt_hud_in_liveview() ? 1u : 0u;
        (void)le_z5ii_bridge_tick(&v60.le_bridge, &live, NULL);
    }
}

/* Standby pause & wake rearm */
static void v060_pause_standby(void) {
    v060_du1_wipe_all();
    unlocks_gate_set_quiesced(&v60.gate, true);
    v60.grid9_dispatch.enabled = 0u;
    le_z5ii_bridge_drain(&v60.le_bridge, NULL);
}

static bool v060_rearm_after_wake(void) {
    v060_sync_gates();
    return v060_arm_slots();
}

/* Hot-eject / shutdown teardown (defers font slot detach until GUI dormant) */
static void v060_shutdown_retire(void) {
    v060_du1_wipe_all();
    unlocks_gate_on_card_eject(&v60.gate);
    v60.grid9_dispatch.enabled = 0u;
    atomic_store_explicit(&v60.e1.armed, 0u, memory_order_release);
    le_z5ii_bridge_drain(&v60.le_bridge, NULL);
    (void)font_v060_withdraw(0);
    v060_disarm_slots(false); /* Keep U137 bypass alive until GUI unpublish detaches Slot 1 */
}

/* Called under GUI mutex inside v050_unpublish() when all pages (incl. Page 7) are dormant! */
void v060_gui_on_unpublish(void) {
    (void)font_v060_withdraw(1);
    atomic_store(&v60.font_online, 0u);
    atomic_store(PTR(V60_CTRL_FONT_U137), 0);
}

#endif /* Z5_V060 */
