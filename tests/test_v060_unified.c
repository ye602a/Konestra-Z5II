/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 Unified Host ASan/UBSan Integration Test Suite.
 * Exercises EVERY integrated Wave A module + Pool 0 arbiter + real FONT_V060.HIF. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "../port-z5ii/v050/pool0_arbiter.h"
#include "../port-z5ii/v060/v060_layout.h"
#include "../port-z5ii/v060/v060_menu_ui.h"
#include "../port-z5ii/v060/emulora_e1_pc.h"
#include "../port-z5ii/v060/emulora_e2_post.h"
#include "../port-z5ii/v060/emulora_e3_audio.h"
#include "../port-z5ii/v060/unlocks_cfg.h"
#include "../port-z5ii/v060/usb_c_unlock.h"
#include "../port-z5ii/v060/focus_box_color.h"
#include "../port-z5ii/v060/dx_fx_unlock.h"
#include "../port-z5ii/v060/hl_metering.h"
#include "../port-z5ii/v060/fn3_combo.h"
#include "../port-z5ii/v060/vf_du1_coordinator.h"
#include "../port-z5ii/v060/longexp_z5ii_bridge.h"
#include "../port-z5ii/v060/grid_9_u82.h"
#include "../port-z5ii/v060/font_slot1_v060.h"

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
        g_failures++; \
    } \
} while (0)

static void test_pool0_arbiter(void) {
    Pool0 p0 = {0};
    const unsigned rich = P0_FLOOR + P0_LONGEXP_BYTES + P0_RESERVE + 65536u;
    const unsigned tight = P0_FLOOR + 1024u;
    CHECK(atomic_load(&p0.owner) == P0_IDLE, "pool0 starts idle");
    CHECK(pool0_idle_use(&p0, P0_SCAN), "pool0 scan begin");
    CHECK(!pool0_emulora_begin(&p0, rich), "pool0 emulora blocked by scan");
    CHECK(!pool0_longexp_begin(&p0, rich), "pool0 longexp blocked by scan");
    CHECK(!pool0_wireless_begin(&p0, rich), "pool0 wireless blocked by scan");
    CHECK(pool0_idle_release(&p0, P0_SCAN), "pool0 scan end");
    CHECK(atomic_load(&p0.owner) == P0_IDLE, "pool0 idle after scan end");

    CHECK(!pool0_emulora_begin(&p0, tight), "pool0 emulora rejects below floor");
    CHECK(pool0_emulora_begin(&p0, rich), "pool0 emulora begin");
    CHECK(atomic_load(&p0.owner) == P0_EMULORA_POST, "pool0 owner emulora");
    CHECK(!pool0_longexp_begin(&p0, rich), "pool0 longexp blocked by emulora");
    CHECK(!pool0_wireless_begin(&p0, rich), "pool0 wireless blocked by emulora");
    CHECK(pool0_emulora_end(&p0), "pool0 emulora end");
    CHECK(atomic_load(&p0.owner) == P0_IDLE, "pool0 idle after emulora");

    CHECK(!pool0_longexp_begin(&p0, tight), "pool0 longexp rejects below floor");
    CHECK(pool0_longexp_begin(&p0, rich), "pool0 longexp begin");
    CHECK(atomic_load(&p0.owner) == P0_LONGEXP, "pool0 owner longexp");
    CHECK(!pool0_emulora_begin(&p0, rich), "pool0 emulora blocked by longexp");
    CHECK(!pool0_wireless_begin(&p0, rich), "pool0 wireless blocked by longexp");
    CHECK(pool0_longexp_end(&p0), "pool0 longexp end");
    CHECK(atomic_load(&p0.owner) == P0_IDLE, "pool0 idle after longexp");
}

static uint32_t g_mock_cond_ret = 1u;
static uint32_t mock_stock_cond(void) { return g_mock_cond_ret; }

static void test_menu_ui_and_help(void) {
    CHECK(V060_HELP_COUNT == 56, "exact 56 bilingual help notes");
    CHECK(V060_LABEL_TOTAL_END - V060_N <= V060_Z5_SLOTS, "slots fit in 256");

    /* Verify every single static .rodata UTF-16LE help note resolves in both ZH and EN */
    for (int i = 0; i < V060_HELP_COUNT; i++) {
        const uint16_t *p_zh = NULL, *p_en = NULL;
        uint32_t b_zh = 0, b_en = 0;
        int32_t tid = (int32_t)(V060_LABEL_HELP_BASE + i);
        CHECK(v060_help_resolve(8, tid, true, &p_zh, &b_zh) && p_zh && b_zh >= 4u,
              "help ZH resolves");
        CHECK(v060_help_resolve(0, tid, true, &p_en, &b_en) && p_en && b_en >= 4u,
              "help EN resolves");
        CHECK(v060_help_resolve(8, tid, false, &p_zh, &b_zh) && p_zh && *p_zh == 0u && b_zh == 0u,
              "help returns blank when inactive");
    }

    /* Verify descriptor wiring, bit 0x80 clearing, and SLOT(7) dormant guard */
    V060NativeRow rows[16];
    V060NativeEvent evs[16][V060_NATIVE_EVENTS];
    memset(rows, 0, sizeof rows);
    memset(evs, 0, sizeof evs);
    for (unsigned i = 0; i < 16; i++) {
        rows[i].word[0] = V060_LABEL_ROW + i;
        rows[i].word[4] = 0x001010C0u; /* simulate polluted row[48] bit 0x80 */
        rows[i].word[6] = 0x7fa0u + i;
        evs[i][16].event = 1015u; /* terminal */
    }
    unsigned cnt = v060_page_row_count(V060_W_SHOOT);
    CHECK(cnt == 7u, "Viewfinder page has 7 rows");
    v060_apply_page_descriptors(rows, evs, V060_W_SHOOT, cnt, 16u, 0xA17001000ULL);
    for (unsigned i = 0; i < cnt; i++) {
        CHECK((rows[i].word[4] & V060_W_BIT80_MASK) == 0u, "bit 0x80 cleared on every row");
        CHECK(rows[i].word[1] >= V060_LABEL_HELP_BASE, "help_body_tid set in word[1]");
        CHECK(evs[i][16].event == 0x02DCu && evs[i][16].next == 7u, "event 0x02DC -> Page 7");
        CHECK(evs[i][17].event == 1015u, "terminal preserved at slot 17");
    }

    /* Dormancy guard MUST block unpublish when Page 7 (SLOT(7)) is active */
    V060NativeDescriptor desc_main = { .rows = (uintptr_t)rows, .count = cnt };
    V060NativePage p_setup = {0}, p_main = { .descriptor = (uintptr_t)&desc_main }, p_hello = {0}, p_help = {0}, p_lv = {0};
    CHECK(v060_dormant_blocks_unpublish(&p_help, &p_setup, &p_main, &p_hello, &p_help),
          "SLOT(7) open blocks hot-eject unpublish");
    CHECK(!v060_dormant_blocks_unpublish(&p_lv, &p_setup, &p_main, &p_hello, &p_help),
          "LiveView root allows unpublish");

    CHECK(v060_help_cond(&p_main, &p_main, &p_hello, false, mock_stock_cond) == 1u,
          "help cond true on ZUI_MAIN");
    CHECK(v060_help_cond(&p_main, &p_main, &p_hello, true, mock_stock_cond) == 0u,
          "help cond false when stopped");
    CHECK(v060_row_id_skips_global_gray_table(0x7fa0u), "private row id skips global gray table");
}

static void test_emulora_e1_e2_e3(void) {
    /* E1: Dedicated PC entry leaving Stock Neutral 100% untouched */
    uint8_t neutral80[EM_E1_PARAMS_BYTES];
    for (unsigned i = 0; i < EM_E1_PARAMS_BYTES; i++) neutral80[i] = (uint8_t)(i ^ 0x5Au);
    EmE1Context e1;
    CHECK(em_e1_init(&e1, neutral80), "e1 init");
    atomic_store(&e1.armed, 1u);
    atomic_store(&e1.u137_font_ok, 1u);

    uint8_t rec_em[EM_E1_PC_REC_BYTES], rec_neu[EM_E1_PC_REC_BYTES];
    memset(rec_em, 0xCC, sizeof rec_em);
    memset(rec_neu, 0xDD, sizeof rec_neu);
    uint32_t lid_morning = EM_E1_LID_MORNING, lid_neutral = EM_E1_LID_NEUTRAL;
    CHECK(em_e1_on_u263_pc_rec(&e1, &lid_morning, rec_em, 0xA05000000ULL, false),
          "U263 rewrites lid=0x0C");
    CHECK(!em_e1_on_u263_pc_rec(&e1, &lid_neutral, rec_neu, 0xA05001000ULL, false),
          "U263 leaves Stock Neutral untouched");
    CHECK(rec_neu[0] == 0xDDu && rec_neu[EM_E1_PC_OFF_PARAMS0] == 0xDDu,
          "Stock Neutral bytes completely unmodified");
    CHECK(em_e1_u228_should_apply_2a(&e1, 0xA05000000ULL, rec_em, true),
          "U228 applies .2A to tagged Emulora rec");
    CHECK(!em_e1_u228_should_apply_2a(&e1, 0xA05001000ULL, rec_neu, true),
          "U228 NEVER applies .2A to Stock Neutral");
    CHECK(em_e1_text_override(&e1, EM_E1_TID_MORNING, true) != NULL, "E1 ZH label active");
    CHECK(em_e1_nvm_enum_is_stock_safe(EM_E1_RAW_MORNING), "NVM 0x09 safe on stock reboot");
    CHECK(!em_e1_safe_teardown(&e1, EM_E1_PAGE_053, 0u, NULL, NULL),
          "E1 defers teardown inside 0x53");
    CHECK(em_e1_safe_teardown(&e1, EM_E1_PAGE_ROOT_LV, 0u, NULL, NULL),
          "E1 tears down cleanly at root 1590");

    /* E2: Gate rejects NEF/burst/low-batt; runs bit-exact on main single-shot JPG */
    EmE2Config cfg = em_e2_default_config();
    CHECK(cfg.date_style == EM_DATE_OFF, "E2 date stamp OFF by default");
    cfg.enabled = 1u;
    cfg.date_style = EM_DATE_YY_MM_DD;
    EmE2GateInput gin = {
        .shoot_kind = EM_SHOOT_SINGLE_RAW_JPG,
        .member_kind = EM_MEMBER_MAIN_JPG,
        .battery_pct = 50u,
        .pool0_free_bytes = 8500000u,
        .pool0_owner = 0u,
        .imb_scratch_ready = 1u,
        .budget_ms_left = 120u,
        .width = 64u,
        .height = 64u,
    };
    EmE2BypassReason br = EM_BYPASS_NONE;
    CHECK(em_e2_gate_allow(&cfg, &gin, &br), "E2 allows main single JPG");
    gin.member_kind = EM_MEMBER_NEF_RAW;
    CHECK(!em_e2_gate_allow(&cfg, &gin, &br) && br == EM_BYPASS_NOT_MAIN_JPG, "E2 rejects NEF RAW");
    gin.member_kind = EM_MEMBER_NEF_PREVIEW;
    CHECK(!em_e2_gate_allow(&cfg, &gin, &br), "E2 rejects NEF preview");
    gin.member_kind = EM_MEMBER_MAIN_JPG;
    gin.battery_pct = 10u;
    CHECK(!em_e2_gate_allow(&cfg, &gin, &br) && br == EM_BYPASS_LOW_BATTERY,
          "E2 bypasses at <=10% battery (floor=11)");
    gin.battery_pct = 50u;
    gin.shoot_kind = EM_SHOOT_BURST_CH;
    CHECK(!em_e2_gate_allow(&cfg, &gin, &br) && br == EM_BYPASS_NOT_SINGLE, "E2 bypasses burst");

    uint8_t ybuf[64 * 64], uvbuf[64 * 64];
    uint8_t *work = (uint8_t *)calloc(1, EM_E2_WORK_BYTES);
    CHECK(work != NULL, "E2 scratch alloc");
    memset(ybuf, 220, sizeof ybuf);
    memset(uvbuf, 128, sizeof uvbuf);
    const uint8_t raw_rtc[7] = { 0xEA, 0x07, 12, 30, 14, 25, 0 }; /* 2026-12-30 */
    EmE2Job job = {
        .y = ybuf, .uv = uvbuf, .work = work,
        .y_bytes = sizeof ybuf, .uv_bytes = sizeof uvbuf, .work_bytes = EM_E2_WORK_BYTES,
        .width = 64u, .height = 64u, .seed = 0x12345678u,
        .cfg = cfg, .rtc_date = em_e2_parse_meta_rtc(raw_rtc),
    };
    CHECK(job.rtc_date.year == 2026u && job.rtc_date.month == 12u && job.rtc_date.day == 30u,
          "E2 RTC meta+0x2528 parse");
    CHECK(em_e2_run_full(&job) == 0, "E2 halation + grain + date stamp full run");
    free(work);

    /* E2 32-slot .2A catalog validation */
    EmE2RecipeCatalog cat;
    em_e2_catalog_init(&cat);
    uint8_t blob2a[EM_E2_2A51_FILE_SZ];
    memset(blob2a, 0, sizeof blob2a);
    blob2a[0] = '2'; blob2a[1] = 'A'; blob2a[2] = '5'; blob2a[3] = '1';
    uint32_t body_sz = EM_E2_2A51_BODY_SZ;
    memcpy(blob2a + 4, &body_sz, 4);
    uint32_t crc = em_e2_crc32(blob2a + 12, EM_E2_2A51_BODY_SZ);
    memcpy(blob2a + 8, &crc, 4);
    CHECK(em_e2_catalog_add(&cat, "01_Velvia100.2A", blob2a, sizeof blob2a) && cat.count == 1u,
          "E2 32-slot .2A catalog add");

    /* E3: +0U Audio engine preserves AF/UI beep slots 8/9 and prevents AUDIOAPL deadlock */
    EmE3C120Ram ram;
    memset(&ram, 0, sizeof ram);
    ram.af_beep_slot8_guard = 0xA1C317980ULL;
    ram.ui_beep_slot9_guard = 0xA1C319800ULL;
    ram.audioapl_state = 1u; /* safe active state (bit 0 set -> wait! 0x31 has bit 0!) */
    CHECK(em_e3_is_apl_deadlock_state(0x00u), "AUDIOAPL state 0 is deadlock");
    CHECK(em_e3_is_apl_deadlock_state(0x04u), "AUDIOAPL state 4 is deadlock");
    CHECK(!em_e3_is_apl_deadlock_state(0x01u), "AUDIOAPL state 1 is safe");
    CHECK(!em_e3_pool0_can_hold_pcm(7864320u, 4096u, true), "E3 protects Pool 0 floor");
    EmE3AudioEngine e3;
    CHECK(em_e3_init(&e3, &ram, NULL, NULL), "E3 init");
    CHECK(em_e3_resolve_sound_ptr(&ram, 8u) == ram.af_beep_slot8_guard, "AF beep slot 8 untouched");
    CHECK(em_e3_resolve_sound_ptr(&ram, 9u) == ram.ui_beep_slot9_guard, "UI beep slot 9 untouched");
}

static uint32_t s_usb_mode = Z5II_USB_MODE_MTP_PTP;
static uint32_t mock_usb_mode(void) { return s_usb_mode; }
static uint32_t mock_ptp_host(void) { return 0u; }
static uint32_t mock_usb_conn(void) { return 1u; }
static uint32_t mock_movie_usb(void) { return s_usb_mode; }

static uint32_t s_f2_draw_calls = 0;
static uint32_t s_f2_last_color = 0;
static void mock_f2_draw(uint32_t screen, uint32_t kind, void *fb,
                         const F2ScreenDims *dims, const F2BoxRect *rect, uint32_t color) {
    (void)screen; (void)kind; (void)fb; (void)dims; (void)rect;
    s_f2_draw_calls++;
    s_f2_last_color = color;
}

static uint32_t mock_hl_rescale(int32_t unit, HlFraction *f) {
    (void)unit;
    return (uint32_t)f->value;
}

static void test_community_unlocks(void) {
    /* UX.CFG v1 -> v2 lossless upgrade + CRC validation */
    uint8_t v1[16];
    uint32_t w0 = UX_CFG_MAGIC_V1, w1 = 1u, w2 = 0x15u;
    memcpy(v1 + 0, &w0, 4); memcpy(v1 + 4, &w1, 4); memcpy(v1 + 8, &w2, 4);
    uint32_t c1 = unlocks_crc32(v1, 12);
    memcpy(v1 + 12, &c1, 4);

    UxUnlocksCfg cfg;
    CHECK(unlocks_cfg_decode(v1, sizeof v1, &cfg), "v1 UX.CFG lossless upgrade");
    CHECK(cfg.legacy_v052_mode == 0x15u && cfg.usb_c_unlock == 0u &&
          cfg.disable_auto_dx == 0u && cfg.hl_extra_sixths == 0,
          "v1 upgrade defaults all unlocks to 0");

    cfg.usb_c_unlock = 1u;
    cfg.focus_box_color = F2_AF_COLOR_CYAN;
    cfg.focus_box_border = 1u;
    cfg.disable_auto_dx = 1u;
    cfg.hl_extra_sixths = 12;
    cfg.fn3_action = FN3_ACTION_EMULORA_PREVIEW;
    uint8_t v2[32];
    CHECK(unlocks_cfg_encode(&cfg, v2, sizeof v2) == 32u, "v2 UX.CFG encode 32 B");
    UxUnlocksCfg dec;
    CHECK(unlocks_cfg_decode(v2, sizeof v2, &dec) && dec.hl_extra_sixths == 12 &&
          dec.focus_box_color == F2_AF_COLOR_CYAN, "v2 UX.CFG decode roundtrip");

    UnlocksRuntimeGate gate;
    unlocks_gate_init(&gate);
    gate.card_mounted = 1u;
    unlocks_gate_apply_cfg(&gate, &dec);
    CHECK(unlocks_gate_is_live(&gate), "unlocks gate live");

    /* F1: USB-C unlock obeys MTP busy & UVC passthrough */
    uint8_t mtp_a = 0, mtp_b = 0;
    uint32_t ptp_host = 1;
    UsbCUnlockCtx uctx;
    usb_c_unlock_init(&uctx, &gate, mock_usb_mode, mock_ptp_host, mock_usb_conn,
                      mock_movie_usb, &mtp_a, &mtp_b, &ptp_host);
    s_usb_mode = Z5II_USB_MODE_MTP_PTP;
    CHECK(usb_c_hook_pb_ok(&uctx) == 1u, "F1 unblocks playback when USB idle");
    CHECK(usb_c_hook_subview_connected(&uctx) == 0u, "F1 unblocks subview when USB idle");
    mtp_a = 1u;
    CHECK(usb_c_hook_pb_ok(&uctx) == 0u, "F1 restores lock when MTP busy");
    mtp_a = 0u;
    s_usb_mode = Z5II_USB_MODE_UVC_WEBCAM;
    CHECK(usb_c_hook_movie_rec_usb_mode(&uctx) == Z5II_USB_MODE_UVC_WEBCAM,
          "F1 preserves UVC webcam mode");

    /* F2: Focus box color remaps idle states ONLY, preserves green locked & red warn */
    uint8_t pal0[256 * 4];
    memset(pal0, 0, sizeof pal0);
    uint8_t *pals[1] = { pal0 };
    FocusBoxColorCtx f2;
    focus_box_init(&f2, &gate, mock_f2_draw, pals, 1u, false);
    CHECK(focus_box_filter_state_color(&f2, 0u, Z5II_AF_LOGIC_IDLE_RED) == Z5II_AF_LOGIC_WHITE_SLOT,
          "F2 remaps idle state 0");
    CHECK(focus_box_filter_state_color(&f2, 3u, Z5II_AF_LOGIC_LOCK_GREEN) == Z5II_AF_LOGIC_LOCK_GREEN,
          "F2 preserves locked green state 3");
    CHECK(focus_box_filter_state_color(&f2, 5u, Z5II_AF_LOGIC_WARN_RED) == Z5II_AF_LOGIC_WARN_RED,
          "F2 preserves warning red");
    F2ScreenDims dims = { 1024, 682 };
    F2BoxRect rect = { 100, 100, 160, 160 };
    s_f2_draw_calls = 0;
    focus_box_hook_draw_bar(&f2, Z5II_SCREEN_LCD, 1u, NULL, &dims, &rect, Z5II_PAL_IDLE_WHITE_NORM);
    CHECK(s_f2_draw_calls == 2u && s_f2_last_color == Z5II_PAL_CYAN_NORM,
          "F2 draws 1px black border + cyan core");

    /* F3A: Disable Auto DX Crop + instant card-eject revert */
    DxLensState lens = { .dx_lens_attached = true, .stock_dx_exception = false, .user_selected_area = Z5II_AREA_FX };
    DxDecision dx_dec;
    dx_fx_evaluate(&gate, &lens, &dx_dec);
    CHECK(dx_dec.effective_area == Z5II_AREA_FX && !dx_dec.menu_grayed_out,
          "F3A unlocks FX on DX lens");

    /* F3B: Highlight-weighted metering +-2.0 EV clamped +-3.0 EV, highlight mode only */
    HlMeteringCtx hl;
    hl_metering_init(&hl, &gate, mock_hl_rescale);
    HlFraction hf = { .unit = 192, .value = 192 }; /* stock +1.0 EV */
    (void)hl_hook_program(&hl, 192, &hf, Z5II_METERING_MATRIX);
    CHECK(hf.value == 192, "F3B ignores Matrix metering");
    (void)hl_hook_program(&hl, 192, &hf, Z5II_METERING_HIGHLIGHT);
    CHECK(hf.value == 576, "F3B applies +2.0 EV -> +3.0 EV (576)");
    hf.value = 384; /* +2.0 EV + 2.0 EV -> clamped to +3.0 EV (576) */
    (void)hl_hook_direct(&hl, 192, &hf);
    CHECK(hf.value == 576 && hl.clamped_hits >= 1u, "F3B clamps at +-3.0 EV");

    /* F4: Fn1 + Fn2 Virtual Fn3 zero-interference state machine */
    Fn3ComboCtx fn3;
    fn3_combo_init(&fn3, &gate);
    uint8_t rep[Z5II_SWITCH_REPORT_LEN], copy[Z5II_SWITCH_REPORT_LEN];
    memset(rep, 0, sizeof rep);
    uint32_t sw0 = Z5II_SW0_FN1, sw2 = Z5II_SW2_FN2;
    memcpy(rep + 0, &sw0, 4);
    CHECK(fn3_combo_filter_report(&fn3, rep, copy) == rep, "single Fn1 passes straight through");
    memcpy(rep + 8, &sw2, 4);
    const uint8_t *out_r = fn3_combo_filter_report(&fn3, rep, copy);
    CHECK(out_r == copy && fn3_combo_consume_action(&fn3) == FN3_ACTION_EMULORA_PREVIEW,
          "Fn1+Fn2 chord fires virtual Fn3 once and masks keys");
    /* Priority abort when shutter half-press arrives: shutter bit preserved intact! */
    sw0 = Z5II_SW0_FN1 | Z5II_SW0_RELEASE_HALF;
    memcpy(rep + 0, &sw0, 4);
    const uint8_t *sh_r = fn3_combo_filter_report(&fn3, rep, copy);
    uint32_t out_sw0 = 0;
    memcpy(&out_sw0, sh_r, 4);
    CHECK((out_sw0 & Z5II_SW0_RELEASE_HALF) != 0u && fn3.mailbox.priority_aborts == 1u,
          "shutter overrides chord immediately with shutter bit intact");

    /* Card-eject instantly disables ALL gates */
    unlocks_gate_on_card_eject(&gate);
    CHECK(!unlocks_gate_is_live(&gate), "card eject drops unlocks gate");
    dx_fx_evaluate(&gate, &lens, &dx_dec);
    CHECK(dx_dec.effective_area == Z5II_AREA_DX, "card eject instantly reverts DX crop to stock");
}

static void noop_cache(const void *p, size_t n) { (void)p; (void)n; }

static bool g_le_p0_ok = true;
static uint32_t g_le_vg_submits = 0, g_le_lv_inv = 0;
static bool mock_le_acq(void *c, uint32_t m) { (void)c; (void)m; return g_le_p0_ok; }
static void mock_le_rel(void *c) { (void)c; }
static void *mock_le_alloc(size_t b, void *c) { (void)c; return calloc(1, b); }
static void mock_le_free(void *p, size_t b, void *c) { (void)b; (void)c; free(p); }
static int mock_le_vg(void *c, const Le720VgCmd *cmd) { (void)c; (void)cmd; g_le_vg_submits++; return 0; }
static void mock_le_inv(void *c, uint32_t arg) { (void)c; (void)arg; g_le_lv_inv++; }
static bool mock_le_va(void *c, uint64_t va, size_t n) { (void)c; (void)n; return va != 0; }

static void test_viewfinder_longexp_grid9_font(void) {
    /* DU1 Coordinator: Battery + Focal HUD + 4-Mode Guides coexist with 0 collisions */
    const uint32_t W = 1024, H = 682;
    uint8_t *yuv = (uint8_t *)calloc(1, W * H * 2u);
    uint8_t *alp = (uint8_t *)calloc(1, W * H);
    CHECK(yuv && alp, "DU1 surface alloc");
    VfDu1Surface surf = {
        .yuv = yuv, .alpha = alp, .width = W, .height = H,
        .yuv_stride = W * 2u, .alpha_stride = W
    };
    VfViewportRegs vp = {
        .flags = 1u, .lcd_disp_w = (uint16_t)W, .lcd_disp_h = (uint16_t)H,
        .lcd_l = 0, .lcd_t = 0, .lcd_r = (int16_t)W, .lcd_b = (int16_t)H
    };
    VfDu1CoordState coord;
    memset(&coord, 0, sizeof coord);
    VfDu1CoordInput in = {
        .in_liveview = true, .du1_clock_on = true, .active_dev = VF_DU1_DEV_LCD,
        .batt_en = true, .batt_pct = 82u, .batt_external = false, .batt_valid = true,
        .focal_en = true,
        .lens_raw = { .lens_kind_2c0c = 1u, .focal_cur_dm_2c01 = 500u,
                      .focal_min_dm_2c07 = 240u, .focal_max_dm_2c08 = 700u },
        .guide_preset = VF_GUIDE_4_3,
    };
    CHECK(vf_du1_coord_tick(&coord, &in, &surf, &vp, noop_cache, noop_cache),
          "DU1 coordinator renders all 3 overlays");
    CHECK(coord.batt.drawn && coord.focal.drawn && coord.guides.drawn,
          "batt + focal + 4:3 guides all drawn");
    vf_du1_coord_wipe_all(&coord, true, &surf, noop_cache, noop_cache);
    size_t nonzero_alpha = 0;
    for (size_t i = 0; i < (size_t)W * H; i++) if (alp[i]) nonzero_alpha++;
    CHECK(nonzero_alpha == 0u, "DU1 coordinator wipe leaves 0 residual pixels");
    free(yuv);
    free(alp);

    /* LongExp 720x280 Bridge: rejects <2.0s, runs d7/Bulb, clears & frees to 0 B */
    CHECK(le_z5ii_shutter_raw_to_ds(-12) == 0u, "LongExp ignores <2.0s");
    CHECK(le_z5ii_shutter_raw_to_ds(-48) == 40u, "LongExp decodes 4.0s (-48)");
    LeZ5iiPlatformOps ops = {
        .ctx = NULL, .pool0_try_acquire = mock_le_acq, .pool0_release = mock_le_rel,
        .pool0_alloc = mock_le_alloc, .pool0_free = mock_le_free,
        .dcache_cvac = noop_cache, .vg_submit = mock_le_vg,
        .lv_invalidate = mock_le_inv, .validate_va = mock_le_va,
    };
    LeZ5iiBridge br;
    CHECK(le_z5ii_bridge_init(&br, &ops, LE720_THEME_DARKROOM, LE720_STYLE_VERNIER_2B) == 1,
          "LongExp bridge init");
    le_z5ii_bridge_configure(&br, true, LE720_THEME_DARKROOM, LE720_STYLE_VERNIER_2B, 0u, false);
    LeZ5iiLiveState live = {
        .now_ds = 100u, .type2018 = LE_Z5II_TYPE_EXTENDED, .shutter_raw = -120,
        .init20c2 = 30u, .left24ce = 30u, .cap_state = LE_Z5II_CAP_TIMED_A,
        .vg_active = 1u, .vg_ctx = 0xA05000100ULL, .gui_active = 1u, .card_present = 1u
    };
    uint8_t msg[20] = {0}; /* kind 0 = START */
    CHECK(le_z5ii_on_u65_event(&br, msg, &live), "LongExp U65 queues start");
    (void)le_z5ii_bridge_tick(&br, &live, NULL);
    CHECK(br.frames_drawn >= 1u && br.pool0_held == 1u, "LongExp draws frame & holds P0_LONGEXP");
    le_z5ii_bridge_drain(&br, &live);
    CHECK(br.pool0_held == 0u && br.clears_emitted >= 1u && br.lv_invalidations >= 1u,
          "LongExp drain emits SRC clear, LV invalidate, and releases P0_LONGEXP");

    /* Grid 9 U82 (U83=0) */
    Grid9State g9;
    CHECK(grid9_init(&g9) == 1, "Grid9 init");
    g9.enabled = 1u;
    g9.photo_sel = 7u; /* extended 9-grid value */
    CHECK(grid9_hook_u71_prop_read(&g9, GRID9_PROP_PHOTO_D16, 0u) == 7u,
          "Grid9 U71 returns extended value");
    char gbuf[64];
    CHECK(grid9_cfg_format(&g9, gbuf, sizeof gbuf) > 0, "Grid9 cfg format");
    Grid9State g9b;
    grid9_init(&g9b);
    CHECK(grid9_cfg_parse(&g9b, gbuf, strlen(gbuf)) == 1 && g9b.photo_sel == 7u,
          "Grid9 cfg roundtrip");

    /* Real 120-glyph FONT_V060.HIF SHA-256 verification */
    FILE *fp = fopen("build/v060-assets/FONT_V060.HIF", "rb");
    CHECK(fp != NULL, "open build/v060-assets/FONT_V060.HIF");
    if (fp) {
        uint8_t *fbuf = (uint8_t *)malloc(FONT_V060_PACK_BYTES);
        size_t nread = fread(fbuf, 1, FONT_V060_PACK_BYTES, fp);
        fclose(fp);
        CHECK(nread == FONT_V060_PACK_BYTES, "FONT_V060.HIF exact 42,570 B");
        CHECK(font_v060_verify_sha256(fbuf, nread) == 1,
              "FONT_V060.HIF matches pinned 120-glyph SHA-256");
        fbuf[100] ^= 1u;
        CHECK(font_v060_verify_sha256(fbuf, nread) == 0,
              "corrupted FONT_V060.HIF rejected by SHA-256");
        free(fbuf);
    }
}

int main(void) {
    test_pool0_arbiter();
    test_menu_ui_and_help();
    test_emulora_e1_e2_e3();
    test_community_unlocks();
    test_viewfinder_longexp_grid9_font();
    if (g_failures == 0) {
        printf("PASS test_v060_unified (0 failures)\n");
        return 0;
    }
    fprintf(stderr, "FAIL test_v060_unified (%d failures)\n", g_failures);
    return 1;
}
