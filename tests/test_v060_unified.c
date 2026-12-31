/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 Unified Host ASan/UBSan Integration Test Suite.
 * Exercises EVERY integrated Wave A module + Pool 0 arbiter + real FONT_V060.HIF. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "../port-z5ii/v050/pool0_arbiter.h"
#include "../port-z5ii/v060/af_stage.h"
#include "../port-z5ii/v050/wd_scan.h"
#include "../port-z5ii/zsp/zsp_catalog.h"
#include "../port-z5ii/v060/v060_layout.h"
#include "../port-z5ii/v060/v060_menu_ui.h"
#include "../port-z5ii/v060/v060_runtime.h"
#include "../port-z5ii/v060/emulora_e1_pc.h"
#include "../port-z5ii/v060/emulora_e2_post.h"
#include "../port-z5ii/v060/unlocks_cfg.h"
#include "../port-z5ii/v060/usb_c_unlock.h"
#include "../port-z5ii/v060/focus_box_color.h"
#include "../port-z5ii/v060/hl_metering.h"
#include "../port-z5ii/v060/fn3_combo.h"
#include "../port-z5ii/v060/vf_du1_coordinator.h"
#include "../port-z5ii/v060/longexp_z5ii_bridge.h"
#include "../port-z5ii/v060/grid_9_u82.h"
#include "../port-z5ii/v060/font_slot1_v060.h"

static bool g_font_online = true;
bool v060_font_online(void) { return g_font_online; }

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
        g_failures++; \
    } \
} while (0)

typedef struct { unsigned bytes, attempts, freed; bool fail; } MockPool;
static bool pool_live(void *ctx,unsigned epoch) { (void)ctx; return epoch==1; }
static unsigned pool_remaining(void *ctx) { return ((MockPool *)ctx)->bytes; }
static void *pool_alloc(void *ctx,unsigned bytes) {
    MockPool *m=ctx;
    ++m->attempts;
    if (m->fail) return NULL;
    m->bytes-=bytes;
    return m;
}
static void pool_free(void *ctx,void *block) {
    MockPool *m=ctx;
    CHECK(m==block,"AF releases its own allocation");
    ++m->freed;
    m->bytes+=P0_MODEL;
}
static M3Pool font_report;
static unsigned font_queries;
static bool font_query_ok;
bool m3_read_pool(unsigned index,M3Pool *out) {
    CHECK(index==0,"query Pool 0 only");
    ++font_queries;
    *out=font_report;
    return font_query_ok;
}
static void test_font_budget(void) {
    const unsigned bytes=sizeof(FontV060Pool)+64u, need=bytes+P0_RESERVE;
    CHECK(pool0_font_ok(P0_FLOOR+need,bytes) && !font_queries,"tail fast path");
    font_report=(M3Pool){.total=P0_FLOOR+P0_MODEL,.largest=P0_MODEL,.tail=P0_FLOOR-128};
    CHECK(!pool0_font_ok(font_report.tail,bytes),"failed query must block font");
    font_query_ok=true;
    CHECK(pool0_font_ok(font_report.tail,bytes) && font_queries==2,"AF hole admits HIF");
    font_report.total=P0_FLOOR+need-1;
    CHECK(!pool0_font_ok(font_report.tail,bytes),"total must protect the floor");
    ++font_report.total;
    font_report.largest=need-1;
    CHECK(!pool0_font_ok(font_report.tail,bytes),"fragmented free list");
    ++font_report.largest;
    CHECK(pool0_font_ok(font_report.tail,bytes),"exact free list boundary");
}
static void test_boot_pressure(void) {
    CHECK(Z_BOOT_LOW_MEM==27 && Z_DEFERRED==26 && P0_FLOOR==7864320,"stable AF status ABI");
    const unsigned lows[]={9102352,9158096,9453184};
    Pool0 p={0};
    MockPool m={0};
    Pool0Ops ops={.ctx=&m,.live=pool_live,.remaining=pool_remaining,
                  .allocate=pool_alloc,.release=pool_free};
    bool low=false;
    for (unsigned i=0;i<sizeof lows/sizeof *lows;i++) {
        m.bytes=lows[i];
        CHECK(!pool0_try_begin(&p,&ops,1,&low) && low && !m.attempts && p.owner==P0_IDLE,
              "low admission at both R285 samples and exact boundary");
    }
    CHECK(!pool0_try_begin(&p,&ops,0,&low) && !low,"stale generation is not low RAM");
    CHECK(pool0_idle_use(&p,P0_SCAN) && !pool0_try_begin(&p,&ops,1,&low) && !low &&
          pool0_idle_release(&p,P0_SCAN),"busy owner is not low RAM");
    m.bytes=9453185;
    m.fail=true;
    CHECK(!pool0_try_begin(&p,&ops,1,&low) && low && p.owner==P0_IDLE,"fragmented allocation refused");
    m.fail=false;
    void *block=pool0_try_begin(&p,&ops,1,&low);
    CHECK(block && !low && m.bytes==P0_FLOOR+129 && pool0_end(&p,&ops,block) &&
          m.freed==1 && m.bytes==9453185,"first admissible byte");
}
static void test_at_row(void) {
    char s[15];
    const uint64_t hi=UINT64_C(0xff00fffffffff000), a=UINT64_C(0xff000006162d4000);
    CHECK(v060_par_text(s,(V060Par){a,a})==11 && !strcmp(s,"RWFF/6162D4"),"AT RW page");
    CHECK(v060_par_text(s,(V060Par){hi,1})==14 && !strcmp(s,"R-FF/FFFFFFFFF"),"AT 48-bit PA");
    CHECK(v060_par_text(s,(V060Par){1,a})==11 && !strcmp(s,"-WFF/6162D4"),"AT W only");
    CHECK(v060_par_text(s,(V060Par){9,27})==8 && !strcmp(s,"--F04/0D"),"AT fault codes");
    CHECK(v060_par_text(s,(V060Par){a,hi})==3 && !strcmp(s,"RW!"),"AT inconsistent");
}
static void test_pool0_arbiter(void) {
    Pool0 p0 = {0};
    const unsigned rich = P0_FLOOR + P0_LONGEXP_BYTES + P0_RESERVE + 65536u;
    const unsigned tight = P0_FLOOR + 1024u;
    CHECK(atomic_load(&p0.owner) == P0_IDLE, "pool0 starts idle");
    CHECK(!pool0_live_model_ok(9453184u,false), "AF exact floor defers");
    CHECK(!pool0_live_model_ok(9083440u,false), "67 hardware low memory defers");
    CHECK(!pool0_live_model_ok(9745632u,true), "QEMU stock shell overlap must defer");
    CHECK(pool0_live_model_ok(9745632u,false), "settled live switch has margin");
    CHECK(pool0_live_model_ok(9453184u+262144u+576u*1024u,true), "ample early switch");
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
    CHECK(!pool0_qr_begin(&p0, P0_FLOOR+128, 38880+5476), "QR floor");
    CHECK(pool0_wireless_begin(&p0,rich) && pool0_qr_begin(&p0,rich,38880+5476), "QR in wireless session");
    CHECK(!pool0_idle_use(&p0,P0_SCAN) && !pool0_qr_begin(&p0,rich,38880), "QR exclusive");
    CHECK(pool0_wireless_end(&p0) && p0.owner==P0_QR,"QR survives wireless retire");
    pool0_qr_end(&p0);
    CHECK(p0.owner==P0_IDLE && pool0_wireless_begin(&p0,rich),"wireless reacquire");
    CHECK(pool0_qr_begin(&p0,rich,38880+5476),"QR reacquire");
    pool0_qr_end(&p0);
    CHECK(p0.owner==P0_WIRELESS && pool0_wireless_end(&p0),"QR returns lease");
    CHECK(atomic_load(&p0.owner) == P0_IDLE, "pool0 idle after longexp");
}

static uint32_t g_mock_cond_ret = 1u;
static uint32_t mock_stock_cond(void) { return g_mock_cond_ret; }

static void test_menu_ui_and_help(void) {
    const V060RowSpec *home=v060_home_rows(), *wd=v060_page_rows(V060_W_WIRELESS);
    CHECK(!strcmp(home[V060_W_AF].label_zh,"主体识别") &&
          !strcmp(home[V060_W_AF].label_en,"Subject Detection"),"generic subject selector");
    CHECK(!strcmp(home[V060_W_COLOR].label_zh,"Emulora (SpektraFilm)") &&
          !strcmp(home[V060_W_COLOR].label_en,home[V060_W_COLOR].label_zh),"film name");
    CHECK(!strcmp(home[V060_W_WIRELESS].label_en,"Wireless Transfer") &&
          !strcmp(wd[0].label_zh,"无线快传") && !strcmp(wd[0].label_en,"Wireless Transfer") &&
          !strcmp(wd[7].label_zh,"立即停止") && !strcmp(wd[7].label_en,"Stop Transfer"),"transfer names");
    CHECK(v060_page_row_count(V060_W_COLOR)==10 &&
          v060_page_rows(V060_W_COLOR)[7].help_id==V060_H_COLOR_SHORTCUT &&
          v060_page_rows(V060_W_COLOR)[8].help_id==V060_H_COLOR_WIND &&
          v060_page_rows(V060_W_COLOR)[9].help_id==V060_H_BACK,"shortcut and wind before Back");
    V060State st={0};
    CHECK(v060_page_row_count(V060_W_DEV)==28 && v060_row_is_gray(V060_W_DEV,13,&st) &&
          v060_page_rows(V060_W_DEV)[13].help_id==V060_H_DEV_AT &&
          v060_row_is_gray(V060_W_DEV,26,&st) && !v060_row_is_gray(V060_W_DEV,27,&st),"wind rows then Back");
    CHECK(V060_HELP_COUNT == 53, "exact 53 bilingual help notes");
    CHECK(V060_LABEL_TOTAL_END - V060_N <= V060_Z5_SLOTS, "slots fit in 256");

    /* Verify every single static .rodata UTF-16LE help note resolves in both ZH and EN,
     * and falls back to EN when !v060_font_online() (M-02: 0 missing glyphs without HIF). */
    for (int i = 0; i < V060_HELP_COUNT; i++) {
        const uint16_t *p_zh = NULL, *p_en = NULL, *p_fb = NULL;
        uint32_t b_zh = 0, b_en = 0, b_fb = 0;
        int32_t tid = (int32_t)(V060_LABEL_HELP_BASE + i);
        g_font_online = true;
        CHECK(v060_help_resolve(8, tid, true, &p_zh, &b_zh) && p_zh && b_zh >= 4u,
              "help ZH resolves when font online");
        CHECK(v060_help_resolve(0, tid, true, &p_en, &b_en) && p_en && b_en >= 4u,
              "help EN resolves");
        g_font_online = false;
        CHECK(v060_help_resolve(8, tid, true, &p_fb, &b_fb) && p_fb == p_en && b_fb == b_en,
              "M-02: help ZH falls back to EN when font offline");
        g_font_online = true;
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
    CHECK(cnt == 6u, "Viewfinder page has 6 rows");
    const unsigned ids[]={V060_H_SHOOT_BATT,V060_H_SHOOT_FOCAL,V060_H_SHOOT_GRID9,
                          V060_H_SHOOT_LONGEXP,V060_H_SHOOT_FOCUSBOX,V060_H_BACK};
    for (unsigned i=0;i<6;i++)
        CHECK(v060_page_rows(V060_W_SHOOT)[i].help_id==ids[i],"viewfinder row and help order");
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

static void test_emulora_e1_e2(void) {
    EmE1Context e1={.armed=1,.session=1};
    uint8_t rec[E1_BYTES]="MORNING";
    uint64_t desc=0x43f73050;
    memcpy(rec+0x118,&desc,8); rec[0x110]=2; rec[0x111]=8;
    uintptr_t address=(uintptr_t)rec;
    const unsigned lr[]={0x40e97f40,0x40ef6eac,0x40ef6ea4};
    for (unsigned i=0;i<3;i++) {
        unsigned t=e1_begin(&e1,address,lr[i]), lid=i==2?62:12;
        CHECK(t && e1_finish(&e1,address,lr[i],t,lid,1),"Morning getter tag");
        CHECK(e1_match(&e1,address,i==0)==t && !e1_match(&e1,address,i!=0),"source bank isolation");
        rec[84]^=1;
        CHECK(!e1_match(&e1,address,i==0),"mutated PC rejected");
        rec[84]^=1;
        unsigned n=e1_begin(&e1,address,lr[i]);
        CHECK(!e1_match(&e1,address,i==0),"reuse revokes previous tag first");
        CHECK(!e1_finish(&e1,address,lr[i],n,lid-10,1),"Neutral excluded");
        rec[0x110]=0xc2; rec[0x111]=3;
        CHECK(!e1_finish(&e1,address,lr[i],n,lid,1),"Neutral type rejected");
        rec[0x110]=2; rec[0x111]=8;
        e1.session++;
        CHECK(!e1_finish(&e1,address,lr[i],n,lid,1),"stale generation rejected");
    }
    CHECK(!e1_begin(&e1,address,0x40000000),"unknown caller never tagged");
    uintptr_t y[0x410/8]={0};
    uint8_t stock[E1_TABLE_BYTES],alt[E1_TABLE_BYTES];
    for (unsigned pass=0;pass<2;pass++) {
        uint8_t *data=pass?stock:alt;
        e1_publish((uintptr_t)y,data);
        CHECK(y[e1_offsets[0]/8]==(uintptr_t)data,"publish M1");
        unsigned at=20;
        for (unsigned r=0;r<6;r++) {
            CHECK(y[e1_offsets[1u+r]/8]==(uintptr_t)(data+at),"publish and restore H Set 0");
            CHECK(y[e1_offsets[7u+r]/8]==(uintptr_t)(data+at),"publish and restore H Set 1");
            at+=64;
        }
        for (unsigned c=0;c<3;c++) {
            CHECK(y[e1_offsets[13u+c]/8]==(uintptr_t)(data+at),"publish and restore RGB65");
            at+=130;
        }
        CHECK(at==794,"exact .2A bytes");
    }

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
    for (unsigned i=0;i<=4;i++) {
        V060ExtraCfg ex={.magic=V060_EXTRA_MAGIC,.version=2,.shortcut=i,.grid9=1,.longexp=4};
        ex.crc32=unlocks_crc32(&ex,sizeof ex-4u);
        V060ExtraCfg bad=ex;
        bad.shortcut^=1u;
        CHECK(!v060_extra_decode(&bad),"R3 guides byte covered by CRC");
        CHECK(v060_extra_decode(&ex) && !ex.shortcut && ex.grid9 && ex.longexp==4,
              "R3 V060.CFG ignored guides, preserved grid and exposure");
    }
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
    uint32_t ptp_host = 0;
    UsbCUnlockCtx uctx;
    usb_c_unlock_init(&uctx, &gate, mock_usb_mode, mock_ptp_host, mock_usb_conn,
                      mock_movie_usb, &mtp_a, &mtp_b, &ptp_host);
    s_usb_mode = Z5II_USB_MODE_MTP_PTP;
    CHECK(usb_c_hook_pb_ok(&uctx) == 1u, "F1 unblocks playback when USB idle");
    CHECK(usb_c_hook_subview_connected(&uctx) == 0u, "F1 unblocks subview when USB idle");
    ptp_host=1;
    CHECK(!usb_c_hook_pb_ok(&uctx),"active host blocked");
    ptp_host=0;
    uctx.mtp_busy_b=NULL;
    CHECK(!usb_c_hook_pb_ok(&uctx),"unreadable MTP flag blocked");
    uctx.mtp_busy_b=&mtp_b;
    mtp_a = 1u;
    CHECK(usb_c_hook_pb_ok(&uctx) == 0u, "F1 restores lock when MTP busy");
    mtp_a = 0u;
    s_usb_mode = Z5II_USB_MODE_UVC_WEBCAM;
    CHECK(usb_c_hook_movie_rec_usb_mode(&uctx) == Z5II_USB_MODE_UVC_WEBCAM,
          "F1 preserves UVC webcam mode");

    /* F2: Focus box color remaps idle states ONLY, preserves green locked & red warn */
    uint8_t pal[14][1024],*pals[14];
    memset(pal,0x52,sizeof pal);
    for (unsigned i=0;i<14;i++) pals[i]=pal[i];
    FocusBoxColorCtx f2;
    focus_box_init(&f2, &gate, mock_f2_draw, pals, 14u, false);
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

    const uint8_t expected[2][8]={{0,255,255,255,0,63,63,255},{0xb2,0xab,1,255,0x2c,0x8a,0x61,255}};
    for (unsigned i=0;i<14;i++)
        CHECK(!memcmp(pal[i]+4*Z5II_PAL_CYAN_NORM,expected[i>=7],8),"cyan RGBA and Q20 YCbCrA");
    focus_box_restore(&f2);
    for (unsigned i=0;i<sizeof pal;i++) CHECK(((uint8_t *)pal)[i]==0x52,"exact palette restoration");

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
    rep[38]=3; /* persistent mode switch */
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

    CHECK(!fn3_combo_consume_action(&fn3),"consume once");
    for (unsigned i=16;i<52;i++) {
        fn3_combo_init(&fn3,&gate);
        memset(rep,0,sizeof rep);
        (void)fn3_combo_filter_report(&fn3,rep,copy);
        sw0=Z5II_SW0_FN1;
        memcpy(rep,&sw0,4); memcpy(rep+8,&sw2,4); rep[i]=3;
        CHECK(fn3_combo_filter_report(&fn3,rep,copy)==rep &&
              !fn3_combo_consume_action(&fn3),"dial delta or switch edge outranks chord");
    }
    /* Card-eject instantly disables ALL gates */
    unlocks_gate_on_card_eject(&gate);
    CHECK(!unlocks_gate_is_live(&gate), "card eject drops unlocks gate");
}

static void noop_cache(const void *p, size_t n) { (void)p; (void)n; }

static bool g_le_p0_ok = true;
static uint32_t g_le_vg_submits = 0, g_le_clears = 0;
static bool mock_le_acq(void *c, uint32_t m) { (void)c; (void)m; return g_le_p0_ok; }
static void mock_le_rel(void *c) { (void)c; }
static void *mock_le_alloc(size_t b, void *c) { (void)c; return calloc(1, b); }
static void mock_le_free(void *p, size_t b, void *c) { (void)b; (void)c; free(p); }
static bool mock_le_vg(const LeZ5iiLiveState *live, const Le720VgCmd *cmd) {
    CHECK(live->display_on && !live->ui_blocked && !cmd->flag_36 && cmd->src_over_flag,"draw only on active OSD");
    CHECK(cmd->dst_rect[0]>=0 && cmd->dst_rect[1]>=100 &&
          cmd->dst_rect[2]<=720 && cmd->dst_rect[3]<=380 &&
          cmd->dst_rect[0]<cmd->dst_rect[2] && cmd->dst_rect[1]<cmd->dst_rect[3],"stamp bounds");
    g_le_vg_submits++;
    return true;
}
static bool mock_le_clear(const LeZ5iiLiveState *live,const LeZ5iiClear *cmd) {
    const LeZ5iiClear expected={0,100,720,280,0,0,0,0};
    CHECK(live->display_on && !live->ui_blocked && !live->standby_or_off &&
          !memcmp(cmd,&expected,sizeof expected),"native transparent clear");
    g_le_clears++;
    return true;
}
static bool mock_le_va(void *c, uint64_t va, size_t n) { (void)c; (void)n; return va != 0; }

static C120Descriptor native_desc[2];
static uintptr_t native_callbacks[2][5],native_actions[]={0x4398c660,0x439c2f40};
static V060NativeEvent actions[16];
static V060NativeRow original_rows[2][7];
const void *grid9_map(uintptr_t a) {
    switch (a) {
    case 0xa028bc0f0ull: return &native_desc[0];
    case 0xa028bdae0ull: return &native_desc[1];
    case 0xa028eee68ull: return native_callbacks[0];
    case 0xa028f0088ull: return native_callbacks[1];
    case 0x4393b124: return original_rows[0];
    case 0x4394df7c: return original_rows[1];
    case 0x4393b200: return &native_actions[0];
    case 0x4394e0b0: return &native_actions[1];
    case 0x4398c660: case 0x439c2f40: return actions;
    default: abort();
    }
}
static uint32_t summary(uint32_t kind,const char *text,uint32_t slot,uint32_t limit,uintptr_t widget) {
    CHECK(kind==1 && (uintptr_t)text==0x42a06e2e && slot==0x3a && limit==0x25 &&
          widget==UINT64_C(0xa61234567),"summary x0..x4 preserved with ROM text");
    return 123;
}
static void test_grid9(void) {
    V060NativePage pages[2]={0},saved[2];
    Grid9State g={0};
    actions[5].event=0x2b2; actions[6].event=0x2b7; actions[11].event=0x2da;
    for (unsigned m=0;m<2;m++) {
        pages[m].identity=(m?0x21fu:0x1ccu)<<16;
        pages[m].descriptor=m?0xa028bdae0ull:0xa028bc0f0ull;
        pages[m].callbacks=m?0xa028f0088ull:0xa028eee68ull;
        native_callbacks[m][0]=m?0x40532d18:0x4052d5c0;
        native_desc[m].d.count=m?7:5;
        native_desc[m].d.rows=m?0x4394df7c:0x4393b124;
        native_desc[m].d.events=m?0x4394e0b0:0x4393b200;
        for (unsigned j=0;j<native_desc[m].d.count;j++) original_rows[m][j].word[6]=(m?0x3288:0x3282)+j;
    }
    memcpy(saved,pages,sizeof pages);
    C120Descriptor backup[2]; memcpy(backup,native_desc,sizeof backup);
    CHECK(grid9_publish(&g,pages,pages+1),"native page clones");
    CHECK(grid9_summary(&g,summary,1,"unused",0x3a,0x25,0xa61234567ull)==123,"stock w0");
    for (unsigned m=0;m<2;m++) {
        pages[m].selected=2; pages[m].tail=m?2:6;
        uintptr_t context[2]={(uintptr_t)&pages[m],0};
        uint32_t (*act)(uintptr_t)=(void *)g.shadow[m].events[m?6:11].callback;
        CHECK(act((uintptr_t)context)==1,"top + cursor activate");
        CHECK(grid9_read(&g,m?0x02001869:0x02001801,1)==(m?4u:8u),"mode-specific property");
    }
    CHECK(grid9_unpublish(&g) && !memcmp(saved,pages,sizeof saved) &&
          !memcmp(backup,native_desc,sizeof backup) && !g.selection[0] && !g.selection[1],
          "both pages and descriptors byte-exact, borrowed values clamped");
}
static uintptr_t font_engine[0x4800/8],font_face[5]={0,0,0,0x42a9240a,319432},ext[2];
static int stock_rc;
static int stock_main(void *engine,void *face) { ((uintptr_t *)engine)[0xe8/8]=(uintptr_t)face; return stock_rc; }
static int stock_slot(void *engine,void *face,unsigned n) {
    CHECK(n==1,"Slot 1 only");
    ((uintptr_t *)engine)[0xf0/8]=(uintptr_t)face;
    return 0;
}
static void *stock_open(void *engine,unsigned kind,const void *data,unsigned bytes) {
    CHECK(!kind && data && bytes==42570,"open validated HIF");
    ext[1]=(uintptr_t)engine;
    return ext;
}
static void stock_forget(void *cache,void *face) {
    CHECK(cache==font_engine+0x4798/8 && (face==font_face || face==ext),"cache owner");
}
static void test_font_drain(uint8_t *data) {
    static _Alignas(64) FontV060Pool p;
    FontV060Api api={stock_main,stock_slot,stock_open,stock_forget};
    CHECK(sizeof p+64==42944 && font_v060_prepare_deferred(&p,&api,data,42570,4),"tight-fit HIF");
    stock_rc=7;
    CHECK(font_v060_slot1_router(font_engine,font_face)==7 && !p.hdr.s.bound,"stock w0");
    stock_rc=0;
    font_engine[0xf0/8]=42;
    CHECK(!font_v060_slot1_router(font_engine,font_face) && font_engine[0xf0/8]==42,"preserve foreign slot");
    font_engine[0xf0/8]=0;
    CHECK(!font_v060_slot1_router(font_engine,font_face) && p.hdr.s.bound==1,"consumer binds");
    CHECK(!font_v060_withdraw(0) && font_engine[0xf0/8]==(uintptr_t)ext,"SysC only retires");
    CHECK(!font_v060_slot1_router(font_engine,font_face) && !font_engine[0xf0/8] &&
          font_v060_withdraw(1) && !font_v060_release_unused(),"consumer unbind, no unconfirmed free");
}

static unsigned translations;
static uintptr_t bad_page;
static V060Par mock_par(uintptr_t va) {
    ++translations;
    uint64_t par=UINT64_C(0xff00000000000000)|va;
    return (V060Par){par,va==bad_page?1:par};
}
static void test_r3(void) {
    _Atomic unsigned owner=0;
    const uintptr_t pages[]={0xa162d4000ull,0xa16400000ull,0xa16463000ull};
    for (unsigned i=0;i<3;i++) {
        bad_page=pages[i];
        CHECK(af_stage_claim(&owner,mock_par)==AF_STAGE_POOL && !owner,"failed AT -> Pool 0");
    }
    bad_page=0;
    translations=0;
    CHECK(af_stage_claim(&owner,mock_par)==AF_STAGE_DRAM && translations==3,"DRAM lease");
    CHECK(af_stage_claim(&owner,mock_par)==AF_STAGE_BUSY && translations==3,"exclusive lease");
    CHECK(!v60_wb_page(mock_par(pages[0]),pages[1]) &&
          !v60_wb_page((V060Par){pages[0],pages[0]},pages[0]),"alias/attr rejection");
    uint32_t du[0x2700/4]={0};
    du[0x2100/4]=3;
    du[0x2200/4]=6;
    du[0x2640/4]=1;
    du[0x2400/4]=1024|(682<<16);
    du[0x2580/4]=2048; du[0x25c0/4]=1024;
    du[0x2440/4]=0x1e4fe400; du[0x2444/4]=0xe;
    du[0x2500/4]=0x1e6fe400; du[0x2504/4]=0xa;
    VfDu1Mmio r={0};
    VfDu1Surface s;
    vf_disp_slot0(du,&r);
    CHECK(!vf_du1_parse_mmio(&r,&s),"2100 is not CONTROL");
    du[0x1200/4]=3;
    vf_disp_slot0(du,&r);
    CHECK(vf_du1_parse_mmio(&r,&s) && (uintptr_t)s.yuv==0xe1e4fe400ull &&
          (uintptr_t)s.alpha==0xe1e6fe400ull,"CONTROL/format 6/WB aliases");
    du[0x15cc/4]=1;
    vf_disp_slot0(du,&r);
    CHECK(!vf_du1_parse_mmio(&r,&s),"only the inactive output is running");
    du[0x1200/4]=2;
    du[0x1280/4]=0x13;
    vf_disp_slot0(du,&r);
    CHECK(vf_du1_parse_mmio(&r,&s),"output 1 uses CONTROL1");
    r.alp_lo=r.yuv_lo[0];
    CHECK(!vf_du1_parse_mmio(&r,&s),"no overlapping planes");
    for (unsigned seq=1;seq<4;seq++) {
        CHECK(wd_radio_arbitrate(1,2,false,false)==1 &&
              !wd_borrow_query_usable(seq,seq-1,1,0xc0a80101) &&
              !wd_borrow_query_usable(seq,seq,0,0) &&
              wd_borrow_query_usable(seq,seq,1,0xc0a80101),"new BORROW session, new ACK");
    }
}

static void test_viewfinder_longexp_grid9_font(void) {
    /* DU1 Coordinator: Battery + Focal HUD coexist with 0 collisions */
    const uint32_t W = 1024, H = 682;
    uint8_t *yuv = (uint8_t *)calloc(1, W * H * 2u);
    uint8_t *alp = (uint8_t *)calloc(1, W * H);
    CHECK(yuv && alp, "DU1 surface alloc");
    VfDu1Surface surf = {
        .yuv = yuv, .alpha = alp, .width = W, .height = H,
        .yuv_stride = W * 2u, .alpha_stride = W
    };
    VfDu1CoordState coord;
    memset(&coord, 0, sizeof coord);
    VfDu1CoordInput in = {
        .in_liveview = true, .du1_clock_on = true, .active_dev = VF_DU1_DEV_LCD,
        .batt_en = true, .batt_pct = 82u, .batt_external = false, .batt_valid = true,
        .focal_en = true,
        .lens_raw = { .lens_kind_2c0c = 1u, .focal_cur_dm_2c01 = 500u,
                      .focal_min_dm_2c07 = 240u, .focal_max_dm_2c08 = 700u },
    };
    CHECK(vf_du1_coord_tick(&coord, &in, &surf, noop_cache, noop_cache),
          "DU1 coordinator renders both overlays");
    CHECK(coord.batt.drawn && coord.focal.drawn,
          "both HUDs drawn");
    CHECK(vf_du1_intact(&coord,&surf,true,true,noop_cache),"keeper intact");
    unsigned mark=(BATT_HUD_Y+8)*W+BATT_HUD_X+8;
    uint8_t saved=alp[mark];
    alp[mark]=0;
    CHECK(!vf_du1_intact(&coord,&surf,true,true,noop_cache),"keeper repaint");
    alp[mark]=saved;
    vf_du1_coord_wipe_all(&coord, true, &surf, noop_cache, noop_cache);
    size_t nonzero_alpha = 0;
    for (size_t i = 0; i < (size_t)W * H; i++) if (alp[i]) nonzero_alpha++;
    CHECK(nonzero_alpha == 0u, "DU1 coordinator wipe leaves 0 residual pixels");
    alp[BATT_HUD_Y*W+BATT_HUD_X]=0xff;
    CHECK(vf_du1_coord_tick(&coord,&in,&surf,noop_cache,noop_cache) &&
          coord.batt.paints==2 && coord.batt.collisions==1,"LV icon avoids battery");
    vf_du1_coord_wipe_all(&coord,true,&surf,noop_cache,noop_cache);
    CHECK(alp[BATT_HUD_Y*W+BATT_HUD_X]==0xff,"stock alpha untouched");
    free(yuv);
    free(alp);
    for (unsigned dev=1;dev<=4;dev+=3) for (unsigned slot=0;slot<3;slot++) {
        unsigned x=dev==1?1024:1280,h=dev==1?682:960;
        VfL1Query q={.width=x,.stride=x,.height=h,.area=x*h,.format=5,
            .base=0xa1e4fe400ull+slot*0x384000,.descriptor=0xa02f97058ull+slot*0x4c0};
        uintptr_t a=q.base+2*x*h;
        CHECK(vf_l1_surface(&surf,dev,&q,q.descriptor,a) && (uintptr_t)surf.alpha==a,
              "C120 native L1 all banks");
        CHECK(!vf_l1_surface(&surf,dev,&q,q.descriptor+8,a) &&
              !vf_l1_surface(&surf,dev,&q,q.descriptor,a+1) &&
              !vf_l1_surface(&surf,2,&q,q.descriptor,a),"L1 rejects torn and HDMI");
        q.format=6;
        CHECK(!vf_l1_surface(&surf,dev,&q,q.descriptor,a),"MMIO format is not query format");
    }

    /* LongExp 720x280 Bridge: rejects <2.0s, runs d7/Bulb, clears & frees to 0 B */
    CHECK(le_z5ii_shutter_raw_to_ds(-12) == 0u, "LongExp ignores <2.0s");
    CHECK(le_z5ii_shutter_raw_to_ds(-48) == 40u, "LongExp decodes 4.0s (-48)");
    LeZ5iiPlatformOps ops = {
        .ctx = NULL, .pool0_try_acquire = mock_le_acq, .pool0_release = mock_le_rel,
        .pool0_alloc = mock_le_alloc, .pool0_free = mock_le_free,
        .dcache_cvac = noop_cache, .vg_submit = mock_le_vg,
        .vg_clear = mock_le_clear, .validate_va = mock_le_va,
    };
    LeZ5iiBridge br;
    CHECK(le_z5ii_bridge_init(&br, &ops, LE720_THEME_DARKROOM, LE720_STYLE_VERNIER_2B) == 1,
          "LongExp bridge init");
    le_z5ii_bridge_configure(&br, true, LE720_THEME_DARKROOM, LE720_STYLE_VERNIER_2B, 0u, false);
    LeZ5iiLiveState live = {
        .now_ds = 100u, .type2018 = LE_Z5II_TYPE_EXTENDED, .shutter_raw = -120,
        .init20c2 = 30u, .left24ce = 30u, .cap_state = LE_Z5II_CAP_TIMED_A,
        .display_on = 1u, .vg_active = 1u, .vg_ctx = 0xA05000100ULL, .gui_active = 1u, .card_present = 1u
    };
    uint8_t msg[20] = {0}; /* kind 0 = START */
    CHECK(le_z5ii_on_u65_event(&br, msg, &live), "LongExp U65 queues start");
    (void)le_z5ii_bridge_tick(&br, &live, NULL);
    CHECK(br.frames_drawn >= 1u && br.pool0_held == 1u, "LongExp draws frame & holds P0_LONGEXP");
    live.vg_ctx=0;
    le_z5ii_bridge_drain(&br,&live);
    CHECK(!br.pool0_held && !br.session.live_bytes && br.clear_pending && !br.clears_emitted,
          "no retained plane or clear against lost context");
    live.vg_ctx=0xA05000100ULL;
    le_z5ii_bridge_drain(&br,&live);
    CHECK(!br.clear_pending && br.clears_emitted==1 && g_le_clears==1,"one deferred clear");
    live.type2018=LE_Z5II_TYPE_NORMAL;
    live.gui_active=0;
    unsigned stamps=g_le_vg_submits;
    CHECK(le_z5ii_on_u65_event(&br,msg,&live),"normal 30s event queued");
    CHECK(le_z5ii_bridge_tick(&br,&live,NULL)==LE720_ACT_HIDDEN && !br.pool0_held &&
          g_le_vg_submits==stamps && g_le_clears==1,"30s blackout with stale live clock");
    live.type2018=LE_Z5II_TYPE_EXTENDED;
    live.gui_active=1;
    for (unsigned i=0;i<4;i++) {
        le_z5ii_bridge_configure(&br,true,1+(i&1),i>>1,0,false);
        live.display_on=0;
        CHECK(le_z5ii_on_u65_event(&br,msg,&live) && le_z5ii_bridge_tick(&br,&live,NULL)==LE720_ACT_HIDDEN,
              "black panel consumes start without painting");
        live.display_on=1;
        CHECK(le_z5ii_on_u65_event(&br,msg,&live) && le_z5ii_bridge_tick(&br,&live,NULL)==LE720_ACT_DRAW,
              "lit countdown");
        if (!i) {
            msg[0]=2;
            CHECK(le_z5ii_on_u65_event(&br,msg,&live),"end queued");
            msg[0]=0;
        } else if (i==1) live.ui_blocked=1;
        else if (i==2) live.standby_or_off=1;
        else live.display_on=0;
        (void)le_z5ii_bridge_tick(&br,&live,NULL);
        CHECK(!br.pool0_held && !br.session.live_bytes && br.clear_pending==!!i,"prompt detach");
        live.ui_blocked=live.standby_or_off=0;
        live.display_on=1;
        (void)le_z5ii_bridge_tick(&br,&live,NULL);
        CHECK(!br.clear_pending && br.clears_emitted==2+i && g_le_clears==2+i,"no stale overlay");
    }

    stamps=g_le_vg_submits;
    CHECK(le_z5ii_on_u65_event(&br,msg,&live),"backlogged START");
    msg[0]=2;
    CHECK(le_z5ii_on_u65_event(&br,msg,&live),"backlogged END");
    (void)le_z5ii_bridge_tick(&br,&live,NULL);
    CHECK(stamps==g_le_vg_submits && !br.pool0_held,"no stale paint after END");

    test_grid9();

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
        test_font_drain(fbuf);
        fbuf[100] ^= 1u;
        CHECK(font_v060_verify_sha256(fbuf, nread) == 0,
              "corrupted FONT_V060.HIF rejected by SHA-256");
        free(fbuf);
    }
}

int main(void) {
    test_r3();
    test_boot_pressure();
    test_font_budget();
    test_at_row();
    test_pool0_arbiter();
    test_menu_ui_and_help();
    test_emulora_e1_e2();
    test_community_unlocks();
    test_viewfinder_longexp_grid9_font();
    if (g_failures == 0) {
        printf("PASS test_v060_unified (0 failures)\n");
        return 0;
    }
    fprintf(stderr, "FAIL test_v060_unified (%d failures)\n", g_failures);
    return 1;
}
