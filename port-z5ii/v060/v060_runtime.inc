/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifdef Z5_V060

#include "../v060/v060_runtime.h"
#include "wolf_lv.h"
#include "../v060/emulora_e1_pc.h"
#include "../v060/usb_c_unlock.h"
#include "../v060/focus_box_color.h"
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

    VfDu1CoordState    du1;
    LeZ5iiBridge       le_bridge;
    Grid9State         grid9;
    _Atomic unsigned   policy, packed[2];
    bool               matrix_owned[2];

    void              *font_raw_alloc;
    FontV060Pool      *font_pool;

    _Atomic uint32_t   initialized;
    _Atomic uint32_t   font_online;
    _Atomic uint32_t   u65_events;
} V060Runtime;

static V060Runtime v60;
#include "wind_observer.inc"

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

static UxUnlocksCfg v60_pending_unlocks;
static V060ExtraCfg v60_pending_extra;

static void film_restore_policy(unsigned tag) {
    if (tag) v60.extra_cfg.pc_entry=(uint8_t)(tag-1);
}
static unsigned film_pending_policy(void) { return v60_pending_extra.pc_entry; }
static unsigned v060_bind(void) { return v60.extra_cfg.pc_entry==2; }
static void v060_grid_load(void);
static void v060_cfg_restore_all(unsigned *mode_io) {
    v060_grid_load();
    uint8_t raw[32];
    unsigned n = 0u;
    char ux_path[] = "A:\\FENESTRA\\UX.CFG";
    ux_path[0] = z5_drive;
    if (ticket() && !v060_cfg_load_zcfg(ux_path, raw, sizeof raw, &n) && n >= 16u) {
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
    if (ticket() && !v060_cfg_load_zcfg(ex_path, (uint8_t *)&ex, sizeof ex, &n) &&
        n == sizeof ex && v060_extra_decode(&ex)) {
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

    case UX_ACT_FILM_SAVE: {
        unsigned d=film_commit;
        *mode_io=(*mode_io&~(unsigned)UX_LUT) | (d&FILM_ON ? UX_LUT:0);
        *v_io=em_unpack(d);
        v60_pending_extra.pc_entry=(uint8_t)film_policy(d);
        return 1;
    }
    case UX_ACT_PC_ENTRY:
        v60_pending_extra.pc_entry = (uint8_t)((v60_pending_extra.pc_entry + 1u) % 3u);
        v_io->bind = (v60_pending_extra.pc_entry == 2u) ? 1u : 0u;
        return 1;
    case UX_ACT_SHORTCUT:
        v60_pending_extra.shortcut ^= 1u;
        return 2;
    case UX_ACT_WIND:
        v60_pending_extra.reserved_audio=(uint8_t)((v60_pending_extra.reserved_audio+1u)%3u);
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

/* ---------------------------------------------------------------------------
 * Trampoline C wrappers (called from U31 low v060_trampolines.S)
 * --------------------------------------------------------------------------- */
static uint32_t v060_stock_usb_mode(void)     { return FN(0x4073A684, uint32_t (*)(void))(); }
static uint32_t v060_stock_is_ptp_host(void)  { return FN(0x408028B0, uint32_t (*)(void))(); }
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

#include "native_rc2.inc"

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

/* LongExp platform callbacks wired to Pool 0 arbiter + real GRAPHIC IPC */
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
static bool v060_panel_live(void) {
    if (!batt_hud_du1_clock_on()) return false;
    unsigned dev=FN(0x403a099c,unsigned (*)(void))();
    if (dev!=1 && dev!=4) return false;
    VfDu1Mmio regs;
    VfDu1Surface surf;
    vf_disp_slot0((const volatile uint32_t *)BATT_HUD_DU1_MMIO,&regs);
    return vf_du1_parse_mmio(&regs,&surf);
}

/* Recheck each stamp under the same GUI mutex used by the page publisher.
 * Never enter the wrapper's raw vg* fallback if GRAPHIC isn't running. */
static bool v060_le_target(const LeZ5iiLiveState *live) {
    return batt_hud_in_liveview() && v060_panel_live() && le_z5ii_target_ready(live);
}
static bool v060_le_vg_submit(const LeZ5iiLiveState *live,const Le720VgCmd *cmd) {
    v60_gui_lock();
    bool ready=ticket() && v060_le_target(live) &&
               *(volatile uint32_t *)LE_Z5II_RAM_CAP_STATE < LE_Z5II_CAP_CLOSING &&
               (live->type2018!=LE_Z5II_TYPE_NORMAL || *(volatile uint8_t *)LE_Z5II_RAM_GUI_ACTIVE);
    if (ready) FN(LE_Z5II_FN_VG_DRAW,void (*)(const Le720VgCmd *))(cmd);
    v60_gui_unlock();
    return ready;
}
static bool v060_le_vg_clear(const LeZ5iiLiveState *live,const LeZ5iiClear *cmd) {
    v60_gui_lock();
    bool ready=v060_le_target(live);
    if (ready) le_z5ii_native_clear(cmd);
    v60_gui_unlock();
    return ready;
}

/* Sync live gates & subsystem knobs from v60.unlocks_cfg + v60.extra_cfg */
static void v060_sync_gates(void) {
    v60.unlocks_cfg.legacy_v052_mode = ux_mode();
    unlocks_gate_apply_cfg(&v60.gate, &v60.unlocks_cfg);
    unlocks_gate_set_safe_bypass(&v60.gate, (atomic_load(&settings) & M3_SAFE) != 0u);
    unlocks_gate_set_quiesced(&v60.gate, !ux_live());

    v60.policy=v60.extra_cfg.pc_entry;
    film_enabled=v60.extra_cfg.shortcut;
    if (v60.unlocks_cfg.focus_box_color!=F2_AF_COLOR_CYAN) {
        v60_gui_lock();
        focus_box_restore(&v60.fbox);
        v60_gui_unlock();
    }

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

static bool v060_arm_slot(_Atomic uintptr_t *slot,uintptr_t fn);
/* Arm all v0.6.0 control-page slots (called on boot & standby resume) */
static bool v060_arm_slots(void) {
    if (!v060_arm_slot(PTR(V60_CTRL_UNLOCKS_GATE), (uintptr_t)&v60.gate)) return false;
    if (!v060_arm_slot(PTR(V60_CTRL_GRID9_CB),     (uintptr_t)&v60.grid9_dispatch)) return false;
    if (!v060_arm_slot(PTR(V60_CTRL_LONGEXP_U65),  (uintptr_t)v060_u65_observer)) return false;
    if (!v060_arm_slot(PTR(V60_CTRL_E1_STILL_2A),  (uintptr_t)v060_e1_mipu_hook)) return false;
    if (atomic_load(&v60.font_online)) {
        if (!v060_arm_slot(PTR(V60_CTRL_FONT_U47), (uintptr_t)v60_font_consumer)) return false;
    }
    return true;
}

static void v060_disarm_slots(bool include_font) {
    atomic_store(PTR(0x7f0),0); /* optional MR01, never armed by RC2 */
    atomic_store(PTR(V60_CTRL_UNLOCKS_GATE), 0);
    atomic_store(PTR(V60_CTRL_GRID9_CB), 0);
    atomic_store(PTR(V60_CTRL_LONGEXP_U65), 0);
    atomic_store(PTR(V60_CTRL_E1_PC_REC), 0);
    /* No remaining private pointers or in-flight packers. Otherwise
     * keep the restoration path available until its last consumer exits. */
    if (!ux.dirty[0] && !ux.dirty[1] && !v60.packed[0] && !v60.packed[1])
        atomic_store(PTR(V60_CTRL_E1_STILL_2A),0);
    if (include_font) {
        atomic_store(PTR(V60_CTRL_FONT_U47), 0);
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

    v60.grid9_dispatch = (V060Grid9Dispatch){
        .magic        = V60_GRID9_MAGIC,
        .enabled      = 0u,
        .fn_u71_prop  = (uintptr_t)v060_g9_u71_prop,
        .fn_u82_psum  = (uintptr_t)v060_g9_summary,
        .fn_u82_vsum  = (uintptr_t)v060_g9_summary,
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
        .vg_clear          = v060_le_vg_clear,
        .validate_va       = NULL,
    };
    (void)le_z5ii_bridge_init(&v60.le_bridge, &le_ops,
                              LE720_THEME_DARKROOM, LE720_STYLE_VERNIER_2B);

    atomic_store(&v60.initialized, 1u);
    v060_sync_gates();
    return v060_arm_slots();
}

/* AF staging has been released before this optional allocation. */
static void v060_boot_mount_font(void) {
    if (!ticket() || atomic_load(&v60.font_online) || !m3_lock(true)) return;
    unsigned need_bytes = (unsigned)sizeof(FontV060Pool) + 64u;
    if (!pool0_font_ok(z5_pool_remaining(), need_bytes) || !ticket()) {
        m3_unlock(true);
        return;
    }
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
        .bind_main    = (FontBindMainFn)(uintptr_t)0x40894608u,
        .bind_slot    = (FontBindSlotFn)(uintptr_t)0x4089464CULL,
        .open_face    = (FontOpenFaceFn)(uintptr_t)0x4089511CULL,
        .forget_cache = (FontForgetCacheFn)(uintptr_t)0x4089DA34ULL,
    };
    if (!font_v060_prepare_deferred(pool, &api, pool->blob, got, FONT_V060_APPROVED_MASK)) {
        FN(Z5_FREE, void (*)(void *))(raw);
        return;
    }
    batt_hud_dcache_cvac(pool->blob,got);
    v60.font_raw_alloc = raw;
    v60.font_pool = pool;
    if (v050_arm(PTR(V60_CTRL_FONT_U47), (uintptr_t)v60_font_consumer)) {
        atomic_store(&v60.font_online, 1u);
    } else if (font_v060_release_unused()) {
        v60.font_raw_alloc=NULL;
        v60.font_pool=NULL;
        FN(Z5_FREE,void (*)(void *))(raw);
    }
}

/* C120 routes both internal displays to DU1. DU0 may be HDMI. */
static bool vf_wb_span(uintptr_t va,size_t len) {
    uintptr_t last=va+len-1;
    for (;;) {
        if (!v60_wb_page(v060_translate(va),va-UINT64_C(0x400000000))) return false;
        va=(va|0x1fffffu)+1;
        if (va>last) break;
    }
    return v60_wb_page(v060_translate(last),last-UINT64_C(0x400000000));
}
static bool v060_du1_probe(VfDu1Surface *out,uint32_t *out_dev) {
    if (!batt_hud_du1_clock_on()) { lv_diag.error=2; return false; }
    unsigned dev=FN(0x403a099c,unsigned (*)(void))();
    if (dev!=1 && dev!=4) { lv_diag.error=3; return false; }
    VfDu1Mmio r;
    vf_disp_slot0((const volatile uint32_t *)BATT_HUD_DU1_MMIO,&r);
    lv_diag.format=r.fmt;
    if (!vf_du1_parse_mmio(&r,out)) { lv_diag.error=4; return false; }
    if (!vf_wb_span((uintptr_t)out->alpha,out->alpha_stride*out->height) ||
        !vf_wb_span((uintptr_t)out->yuv,out->yuv_stride*out->height)) {
        lv_diag.error=5;
        return false;
    }
    if (out_dev) *out_dev=dev;
    return true;
}
void v060_diagnostics(unsigned *out) {
    out[0]=zsp_log.active; out[1]=zsp_log.result; out[2]=zsp_log.low;
    out[3]=af_options; out[4]=lv_diag.live; out[5]=lv_diag.page;
    out[6]=lv_diag.probe ? 1:0; out[7]=lv_diag.error; out[8]=lv_diag.format;
    out[9]=lv_diag.app; out[10]=lv_diag.collisions; out[11]=lv_diag.paints;
}

static void v060_du1_wipe_all(void) {
    if (!v60.du1.batt.mru_count && !v60.du1.focal.mru_count) return;
    VfDu1Surface live;
    bool du1_live = v060_du1_probe(&live, NULL);
    vf_du1_coord_wipe_all(&v60.du1, du1_live, du1_live ? &live : NULL,
                          batt_hud_dcache_civac, batt_hud_dcache_cvac);
}

static void v060_du1_tick(void) {
    static uint64_t refresh;
    static unsigned previous;
    unsigned mode = ux_mode();
    bool batt_on  = (mode & UX_BATT_HUD) != 0u;
    bool focal_on = (mode & UX_FOCAL_HUD) != 0u;
    if (!batt_on && !focal_on) {
        v060_du1_wipe_all();
        return;
    }
    if (!batt_hud_in_liveview()) {
        v060_du1_wipe_all();
#ifdef Z5_DEV
        /* Opening System Diagnostics leaves Live View. Keep the last real
         * probe result visible instead of replacing it with "in menu". */
        if (lv_diag.live) return;
#endif
        lv_diag.error=1;
        return;
    }
    lv_diag.live=lv_diag.live+1;
    VfDu1Surface surf;
    uint32_t dev = 0u;
    if (!v060_du1_probe(&surf, &dev)) {
        v060_du1_wipe_all();
        return;
    }

    lv_diag.probe=lv_diag.probe+1;
    lv_diag.error=0;
    unsigned signature=(mode&(UX_BATT_HUD|UX_FOCAL_HUD));
    uint64_t now=now_ms();
    if (signature==previous && now<refresh &&
        vf_du1_intact(&v60.du1,&surf,batt_on,focal_on,batt_hud_dcache_civac)) return;
    VfDu1CoordInput in;
    memset(&in, 0, sizeof in);
    in.in_liveview  = true;
    in.du1_clock_on = true;
    in.active_dev   = dev;
    in.batt_en      = batt_on;
    in.focal_en     = focal_on;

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
#ifdef Z5_DEV
    if (batt_on && !in.batt_valid) lv_diag.error=7;
#endif
    if (focal_on) {
        VfLensRaw first={0};
        for (unsigned pass=0;pass<2;pass++) {
            in.lens_raw.lens_kind_2c0c    = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_LENS_KIND;
            in.lens_raw.focal_cur_dm_2c01 = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_FOCAL_CUR_DM;
            in.lens_raw.focal_min_dm_2c07 = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_FOCAL_MIN_DM;
            in.lens_raw.focal_max_dm_2c08 = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_FOCAL_MAX_DM;
            uint32_t slot = *(const volatile uint32_t *)(uintptr_t)VF_Z5II_RAM_NONCPU_SLOT;
            in.lens_raw.noncpu_slot_1b33  = slot;
            in.lens_raw.noncpu_fl_dm      = (slot < VF_FOCAL_NONCPU_SLOTS)
                ? *(const volatile uint32_t *)(uintptr_t)(VF_Z5II_RAM_NONCPU_FL_BASE + 4u * slot) : 0u;
            if (!pass) first=in.lens_raw;
            __asm__ volatile("dmb ishld" ::: "memory");
        }
        if (first.lens_kind_2c0c!=in.lens_raw.lens_kind_2c0c ||
            first.focal_cur_dm_2c01!=in.lens_raw.focal_cur_dm_2c01 ||
            first.focal_min_dm_2c07!=in.lens_raw.focal_min_dm_2c07 ||
            first.focal_max_dm_2c08!=in.lens_raw.focal_max_dm_2c08 ||
            first.noncpu_slot_1b33!=in.lens_raw.noncpu_slot_1b33 ||
            first.noncpu_fl_dm!=in.lens_raw.noncpu_fl_dm)
            memset(&in.lens_raw,0,sizeof in.lens_raw);
    }

    VfDu1Surface check;
    unsigned selected;
    if (!batt_hud_in_liveview() || !v060_du1_probe(&check,&selected) ||
        dev!=selected || surf.yuv!=check.yuv || surf.alpha!=check.alpha ||
        !vf_du1_surface_same_geom(&surf,&check)) {
        lv_diag.error=6;
        return;
    }
    previous=signature;
    refresh=now+250;
    (void)vf_du1_coord_tick(&v60.du1, &in, &surf,
                            batt_hud_dcache_civac, batt_hud_dcache_cvac);
    lv_diag.collisions=v60.du1.batt.collisions+v60.du1.focal.collisions;
    lv_diag.paints=v60.du1.batt.paints+v60.du1.focal.paints;
}

/* A single writer owns both MRUs. It never takes a card/GUI lock
 * or enters the allocator. Standby parks the writer before GUI teardown. */
static FxPortTaskScope vf_scope;
static _Alignas(64) uint8_t vf_stack[4096];
static _Atomic unsigned vf_started,vf_pause,vf_parked;
static bool vf_requested(void) {
    return (ux_mode()&(UX_BATT_HUD|UX_FOCAL_HUD));
}
static void vf_keeper(void *arg) {
    (void)arg;
    while (!slim.stop && !(atomic_load(W(4))&4)) {
        bool active=false;
        if (vf_pause || atomic_load(W(0x6a8)) || !ux_live()) {
            v060_du1_wipe_all();
            vf_parked=1;
        } else {
            vf_parked=0;
            if (!vf_pause) {
                v060_du1_tick();
                active=vf_requested() && batt_hud_in_liveview();
            }
        }
        if (fx_port_task_delay_ticks(active ? 6:50)!=FX_OK) break;
    }
    v060_du1_wipe_all();
    vf_parked=1;
    vf_started=0;
    FN(0x40185d98,int32_t (*)(void))();
    for (;;) (void)fx_port_task_delay_ticks(1000);
}
static void vf_start(void) {
    if (!vf_requested() || vf_started || vf_scope.id>0 || !ux_live()) return;
    vf_started=1;
    if (fx_port_task_start_ex(&vf_scope,vf_keeper,NULL,vf_stack,sizeof vf_stack,45,1,
                              UINT32_MAX)!=FX_OK) {
        vf_started=0;
        lv_diag.error=7;
    }
}
static void vf_quiesce(bool stop) {
    vf_pause=1;
    for (unsigned i=0;i<100 && vf_started && (stop || !vf_parked);i++)
        if (fx_port_task_delay_ticks(2)!=FX_OK) break;
    if (vf_started && (stop || !vf_parked)) lv_diag.error=8;
}

static bool wolf_widget_mapped(uintptr_t address) {
    return address>=0xa00000000ull && address<=0xa40000000ull-sizeof(WolfWidget) &&
           !(address&7u) && vf_wb_span(address,sizeof(WolfWidget));
}
static void v060_wolf_tick(void) {
    static uint64_t next;
    if (!af_lv_attempts || now_ms()<next) return;
    if (!e7_same_stamp(af_lv_stamp,af_stamp)) { af_lv_attempts=0; return; }
    next=now_ms()+250;
    if (!ticket() || !batt_hud_in_liveview() || !v060_panel_live()) return;
    v60_gui_lock();
    /* APPLV may still be constructing the object when AF commits.
     * Re-check e7_same_stamp under owner synchronization per RFC v0.2 6f3a1d7. */
    if (!e7_same_stamp(af_lv_stamp,af_stamp)) {
        af_lv_attempts=0;
    } else if (ticket() && batt_hud_in_liveview() && *(volatile uint32_t *)0xa02834398ull==1) {
        --af_lv_attempts;
        af_icon_update();
        Z5Refresh a=z5_icon_before_query(&af_icons,Z5_POOL_A,0,0);
        Z5Refresh b=z5_icon_before_query(&af_icons,Z5_POOL_B,0,0);
        if (a<=Z5_INVALIDATED && b<=Z5_INVALIDATED && ticket() &&
            e7_same_stamp(af_lv_stamp,af_stamp) &&
            wolf_lv_request(wolf_widget_mapped)) af_lv_attempts=0;
    }
    v60_gui_unlock();
}

/* Supervisor loop tick: consume Fn3 chord mailbox & step LongExp bridge */
static void v060_supervisor_tick(void) {
    if (!atomic_load(&v60.initialized)) return;

    /* The FX11 menu snapshot has no active module writer on sample-free boots. */
    if (!z5_count && (atomic_load(W(0x670))!=0x52433241u ||
            atomic_load(W(0x650))!=zsp_log.active || atomic_load(W(0x654))!=zsp_log.result ||
            atomic_load(W(0x658))!=zsp_log.low || atomic_load(W(0x65c))!=af_options)) {
        z5_add(W(0x688),1);
        atomic_store(W(0x650),zsp_log.active);
        atomic_store(W(0x654),zsp_log.result);
        atomic_store(W(0x658),zsp_log.low);
        atomic_store(W(0x65c),af_options);
        atomic_store(W(0x670),0x52433241u);
        z5_add(W(0x688),255);
    }
    wind_service();
    vf_start();
    pc_tick();
    v060_native_tick();
    v060_wolf_tick();
    /* 1. Consume Fn1+Fn2 virtual Fn3 shortcut action */
    uint32_t fn3_act = fn3_combo_consume_action(&v60.fn3);
    if (fn3_act == FN3_ACTION_EMULORA_PREVIEW) {
        (void)ux_request(UX_ACT_PREVIEW);
    } else if (fn3_act == FN3_ACTION_BATTERY_HUD) {
        (void)ux_request(UX_ACT_BATT_HUD);
    }

    /* 2. Step LongExp 720x280 bridge if enabled or currently active/dirty */
    if (atomic_load(&v60.le_bridge.ring_head)!=atomic_load(&v60.le_bridge.ring_tail) ||
        v60.le_bridge.session.timer.active ||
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
        live.display_on     = !live.ui_blocked && v060_panel_live();
        live.surface_id     = *(volatile uint8_t *)LE_Z5II_RAM_SURFACE_ID;
        (void)le_z5ii_bridge_tick(&v60.le_bridge, &live, NULL);
    }
}

static void v060_drain(void) {
    LeZ5iiLiveState live={0};
    live.vg_active=*(const volatile uint32_t *)(uintptr_t)LE_Z5II_RAM_VG_ACTIVE;
    live.vg_ctx=*(const volatile uint64_t *)(uintptr_t)LE_Z5II_RAM_VG_CTX;
    /* The compositor owns teardown on standby/eject. A reversible pause
     * may erase on the next matching, visible LiveView surface. */
    live.standby_or_off=1;
    le_z5ii_bridge_drain(&v60.le_bridge,&live);
    v60_gui_lock();
    pc_install(false);
    focus_box_restore(&v60.fbox);
    v60_gui_unlock();
}
/* Standby pause & wake rearm */
static void v060_pause_standby(void) {
    wind_disarm();
    vf_quiesce(false);
    unlocks_gate_set_quiesced(&v60.gate, true);
    v60.grid9_dispatch.enabled = 0u;
    v060_drain();
}

static bool v060_rearm_after_wake(void) {
    if (!v060_arm_slots()) return false;
    v060_sync_gates();
    vf_pause=0;
    return true;
}

/* Hot-eject / shutdown teardown (defers font slot detach until GUI dormant) */
static void v060_shutdown_retire(void) {
    wind_disarm();
    vf_quiesce(true);
    unlocks_gate_on_card_eject(&v60.gate);
    v60.grid9_dispatch.enabled = 0u;
    v60.grid9.enabled=0;
    (void)font_v060_withdraw(0);
    v060_drain();
    v060_disarm_slots(false); /* Only the font consumer may detach Slot 1. */
}

/* Called under GUI mutex inside v050_unpublish() when all pages (incl. Page 7) are dormant! */
static unsigned v060_unpub_wait;
bool v060_gui_on_unpublish(void) {
    /* H-04: allow APPLV up to ~1 s (20 x 50 ms) to dispatch pc_refresh() on its own thread;
     * if APPLV has already stopped during terminal shutdown, force-restore PC_TABLE so
     * flush_task never stalls permanently before W(0x6a8) = 2. */
    if (atomic_load(&film_ui.slot)) {
        if (slim.stop && ++v060_unpub_wait >= 20u) pc_force_close_shutdown();
        else return false;
    }
    v060_unpub_wait = 0u;
    if (!grid9_unpublish(&v60.grid9)) return false;
    atomic_store(&v60.font_online,0);
    if (font_v060_withdraw(1)) atomic_store(PTR(V60_CTRL_FONT_U47),0);
    /* No font consumer acknowledgement means the callback and HIF stay pinned. */
    return true;
}
#endif
