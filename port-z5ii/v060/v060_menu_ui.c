/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Clean-room v0.6.0 Native Menu IA, Widget Standard & +0U [?] Help Module.
 * Strictly zero .data and zero .bss (100% const .rodata + pure functions). */
#include "v060_menu_ui.h"

extern bool v060_font_online(void);

/* ============================================================================
 * 1. Immutable Bilingual [?] Help Bank (.rodata UTF-16LE, 0 B Resources RAM)
 * ============================================================================ */
typedef struct {
    const uint16_t *zh;
    const uint16_t *en;
    uint16_t zh_bytes;
    uint16_t en_len;
} V060HelpEntry;

#define V060_HELP(name, zh_lit, en_lit) \
    static const uint16_t k_h_zh_##name[] = zh_lit; \
    static const uint16_t k_h_en_##name[] = u##en_lit;
#include "v060_menu_help.inc"
#undef V060_HELP

static const V060HelpEntry k_help_table[V060_HELP_COUNT] = {
#define V060_HELP(name, zh_lit, en_lit) \
    [V060_H_##name] = { \
        k_h_zh_##name, \
        k_h_en_##name, \
        (uint16_t)(sizeof(k_h_zh_##name) - 2u), \
        (uint16_t)(sizeof(k_h_en_##name) - 2u), \
    },
#include "v060_menu_help.inc"
#undef V060_HELP
};

#ifndef Z5_M1
/* ============================================================================
 * 2. Multi-Choice Value Tables (STRICT: 0 boolean "开/关" or "ON/OFF"!)
 * ============================================================================ */
static const char *const wind_zh[] = { "关", "仅记录", "检查 WAV" };
static const char *const wind_en[] = { "Off", "Trace", "Check WAV" };
static const char *const k_val_strength[] = { "100%", "80%", "60%", "40%", "20%", "0%" };

static const char *const k_val_tone_zh[] = { "标准", "柔和淡色", "低对比", "高对比" };
static const char *const k_val_tone_en[] = { "Normal", "Fade", "Soft", "High" };

static const char *const k_val_warmth_zh[] = { "标准 0", "暖调 +1", "暖调 +2", "冷调 -1", "冷调 -2" };
static const char *const k_val_warmth_en[] = { "0", "Warm +1", "Warm +2", "Cool -1", "Cool -2" };

static const char *const k_val_pc_entry_zh[] = { "全局生效", "仅自然", "C1-C9" };
static const char *const k_val_pc_entry_en[] = { "All PCs", "Neutral only", "C1-C9" };

static const char *const k_val_longexp_zh[] = { "关", "2B 暗房", "2B 星野", "2C 暗房", "2C 星野" };
static const char *const k_val_longexp_en[] = { "Off", "2B Dark", "2B Astro", "2C Dark", "2C Astro" };

static const char *const k_val_focusbox_zh[] = { "原厂红", "纯白黑边", "高亮青" };
static const char *const k_val_focusbox_en[] = { "Stock", "White", "Cyan" };

static const char *const k_val_wd_qr_zh[] = { "待机", "打开", "第1步", "显示中", "无 Wi-Fi" };
static const char *const k_val_wd_qr_en[] = { "Idle", "Open", "Step 1", "Showing", "No Wi-Fi" };

static const char *const k_val_wd_mode_zh[] = { "自动", "扫码", "门户" };
static const char *const k_val_wd_mode_en[] = { "Auto", "AP", "Portal" };

static const char *const k_val_hl_meter_zh[] = {
    "原厂 0", "+0.5 EV", "+1.0 EV", "+1.5 EV", "+2.0 EV",
    "-2.0 EV", "-1.5 EV", "-1.0 EV", "-0.5 EV"
};
static const char *const k_val_hl_meter_en[] = {
    "Stock 0", "+0.5 EV", "+1.0 EV", "+1.5 EV", "+2.0 EV",
    "-2.0 EV", "-1.5 EV", "-1.0 EV", "-0.5 EV"
};

/* ============================================================================
 * 3. Complete v0.6.0 Default Menu IA Tables
 * ============================================================================ */
static const V060RowSpec k_home_rows[V060_HOME_COUNT] = {
    { "主体识别", "Subject Detection",           V060_KIND_LINK,       V060_H_HOME_AF,       0, NULL, NULL },
    { "Emulora (SpektraFilm)",      "Emulora (SpektraFilm)",      V060_KIND_LINK,       V060_H_HOME_COLOR,    0, NULL, NULL },
    { "取景与画面",              "Viewfinder and Display", V060_KIND_LINK,       V060_H_HOME_SHOOT,    0, NULL, NULL },
    { "无线快传",      "Wireless Transfer",     V060_KIND_LINK,       V060_H_HOME_WIRELESS, 0, NULL, NULL },
    { "操控与系统",              "Controls and System",    V060_KIND_LINK,       V060_H_HOME_SYSTEM,   0, NULL, NULL },
    { "安全模式",                "Safe Mode",              V060_KIND_PILL,       V060_H_HOME_SAFE,     0, NULL, NULL },
    { "关于",                    "About",                  V060_KIND_LINK_PLAIN, V060_H_HOME_ABOUT,    0, NULL, NULL },
    { "系统诊断",              "System Diagnostics",    V060_KIND_LINK_PLAIN, V060_H_HOME_DEV,      0, NULL, NULL },
};

/* Subpage 0: Subject Detection (14 rows) */
static const V060RowSpec k_af_rows[] = {
    { "0 默认飞机",         "0 Default Airplane", V060_KIND_RADIO,  V060_H_AF_SLOT0,     0, NULL, NULL },
    { "1 槽位 1",           "1 Slot 1",           V060_KIND_RADIO,  V060_H_AF_SLOT_PACK, 0, NULL, NULL },
    { "2 槽位 2",           "2 Slot 2",           V060_KIND_RADIO,  V060_H_AF_SLOT_PACK, 0, NULL, NULL },
    { "3 槽位 3",           "3 Slot 3",           V060_KIND_RADIO,  V060_H_AF_SLOT_PACK, 0, NULL, NULL },
    { "4 槽位 4",           "4 Slot 4",           V060_KIND_RADIO,  V060_H_AF_SLOT_PACK, 0, NULL, NULL },
    { "5 槽位 5",           "5 Slot 5",           V060_KIND_RADIO,  V060_H_AF_SLOT_PACK, 0, NULL, NULL },
    { "6 槽位 6",           "6 Slot 6",           V060_KIND_RADIO,  V060_H_AF_SLOT_PACK, 0, NULL, NULL },
    { "7 槽位 7",           "7 Slot 7",           V060_KIND_RADIO,  V060_H_AF_SLOT_PACK, 0, NULL, NULL },
    { "8 槽位 8",           "8 Slot 8",           V060_KIND_RADIO,  V060_H_AF_SLOT_PACK, 0, NULL, NULL },
    { "当前主体 0",         "Current AF 0",       V060_KIND_INFO,   V060_H_AF_STATUS,    0, NULL, NULL },
    { "兽装强化 (BH-02d)", "Fursuit Enhance (BH-02d)",    V060_KIND_PILL,   V060_H_AF_BH02D,     0, NULL, NULL },
    { "兽装专属图标",        "Wolf Icon",          V060_KIND_PILL,   V060_H_AF_ICON,      0, NULL, NULL },
    { "BHP1 待机",          "BHP1 Wait",          V060_KIND_INFO,   V060_H_AF_BHP1,      0, NULL, NULL },
    { "返回上级",           "Back",               V060_KIND_ACTION, V060_H_BACK,         0, NULL, NULL },
};

/* Subpage 1: Full Emulora / SpektraFilm (9 rows) */
static const V060RowSpec k_color_rows[] = {
    { "实时色彩预览",   "Live Film Preview",     V060_KIND_PILL,   V060_H_COLOR_PREVIEW,  0, NULL, NULL },
    { "色彩配方",       "Film Stock",            V060_KIND_VALUE,  V060_H_COLOR_STOCK,    0, NULL, NULL },
    { "效果强度",       "Strength",              V060_KIND_VALUE,  V060_H_COLOR_STRENGTH, 6, k_val_strength, k_val_strength },
    { "影调与淡色",     "Tone / Fade",           V060_KIND_VALUE,  V060_H_COLOR_TONE,     4, k_val_tone_zh, k_val_tone_en },
    { "色温调整",       "Warmth",                V060_KIND_VALUE,  V060_H_COLOR_WARMTH,   5, k_val_warmth_zh, k_val_warmth_en },
    { "优化校准入口",   "Picture Control Entry", V060_KIND_VALUE,  V060_H_COLOR_PC_ENTRY, 3, k_val_pc_entry_zh, k_val_pc_entry_en },
    { "隐藏创意校准",   "Hide Creative 20",      V060_KIND_PILL,   V060_H_COLOR_HIDE_C20, 0, NULL, NULL },
    { "快捷校准替换为胶片", "Shortcut PC -> Film", V060_KIND_PILL, V060_H_COLOR_SHORTCUT, 0, NULL, NULL },
    { "过片音", "Film Wind", V060_KIND_VALUE, V060_H_COLOR_WIND, 3, wind_zh, wind_en },
    { "返回上级",       "Back",                  V060_KIND_ACTION, V060_H_BACK,           0, NULL, NULL },
};

/* Subpage 2: Viewfinder & Display (6 rows) */
static const V060RowSpec k_shoot_rows[] = {
    { "取景电量 %",     "Battery % HUD",     V060_KIND_PILL,   V060_H_SHOOT_BATT,     0, NULL, NULL },
    { "取景焦距显示",   "Focal Length HUD",  V060_KIND_PILL,   V060_H_SHOOT_FOCAL,    0, NULL, NULL },
    { "原厂 9 档网格",  "Native 9-Grid",     V060_KIND_PILL,   V060_H_SHOOT_GRID9,    0, NULL, NULL },
    { "长曝光游标样式", "Long-Exp Cursor",   V060_KIND_VALUE,  V060_H_SHOOT_LONGEXP,  5, k_val_longexp_zh, k_val_longexp_en },
    { "对焦框配色",     "Focus Box Color",   V060_KIND_VALUE,  V060_H_SHOOT_FOCUSBOX, 3, k_val_focusbox_zh, k_val_focusbox_en },
    { "返回上级",       "Back",              V060_KIND_ACTION, V060_H_BACK,           0, NULL, NULL },
};

/* Subpage 3: Wireless Transfer (9 rows) */
static const V060RowSpec k_wireless_rows[] = {
    { "无线快传",       "Wireless Transfer",             V060_KIND_PILL,   V060_H_WD_POWER,    0, NULL, NULL },
    { "扫码传输",       "Transfer Code",       V060_KIND_VALUE,  V060_H_WD_QR,       5, k_val_wd_qr_zh, k_val_wd_qr_en },
    { "保护即飞",       "Protect-to-Fly",      V060_KIND_PILL,   V060_H_WD_P2F,      0, NULL, NULL },
    { "优先 RAW",       "Prefer RAW",          V060_KIND_PILL,   V060_H_WD_RAW,      0, NULL, NULL },
    { "连接模式",       "Mode",                V060_KIND_VALUE,  V060_H_WD_MODE,     3, k_val_wd_mode_zh, k_val_wd_mode_en },
    { "自动开启 Wi-Fi", "Auto Wi-Fi", V060_KIND_INFO, V060_H_WD_STATUS, 0, NULL, NULL },
    { "无传输任务",     "No active transfer",  V060_KIND_INFO,   V060_H_WD_PROGRESS, 0, NULL, NULL },
    { "立即停止",       "Stop Transfer",        V060_KIND_ACTION, V060_H_WD_STOP,     0, NULL, NULL },
    { "返回上级",       "Back",                V060_KIND_ACTION, V060_H_BACK,        0, NULL, NULL },
};

/* Subpage 4: Controls & System (6 rows) */
static const V060RowSpec k_system_rows[] = {
    { "PC 英文输入",      "PC English Input",      V060_KIND_PILL,   V060_H_SYS_QWERTY,   0, NULL, NULL },
    { "USB-C 回放解锁",   "USB-C Playback Unlock", V060_KIND_PILL,   V060_H_SYS_USBC,     0, NULL, NULL },
    { "高亮测光微调",     "Highlight Metering",    V060_KIND_VALUE,  V060_H_SYS_HL_METER, 9, k_val_hl_meter_zh, k_val_hl_meter_en },
    { "Fn1+Fn2 模拟 Fn3", "Fn1+Fn2 -> Fn3",        V060_KIND_PILL,   V060_H_SYS_FN3,      0, NULL, NULL },
    { "返回上级",         "Back",                  V060_KIND_ACTION, V060_H_BACK,         0, NULL, NULL },
};

/* Subpage 5: About (6 rows) */
static const V060RowSpec k_about_rows[] = {
    { "Konestra Z5II v0.7.0",         "Konestra Z5II v0.7.0",         V060_KIND_INFO,   V060_H_ABOUT_VER,     0, NULL, NULL },
    { "Fenestra 开放相机扩展",         "Fenestra Open Camera Base",    V060_KIND_INFO,   V060_H_ABOUT_BASE,    0, NULL, NULL },
    { "Emulora (SpektraFilm)", "Emulora (SpektraFilm)", V060_KIND_INFO,   V060_H_ABOUT_MODULES, 0, NULL, NULL },
    { "开源项目 / 共享共建",           "Open Source Non-Profit",       V060_KIND_INFO,   V060_H_ABOUT_LICENSE, 0, NULL, NULL },
    { "github.com/ye602a/Konestra-Z5II", "github.com/ye602a/Konestra-Z5II", V060_KIND_INFO, V060_H_ABOUT_REPO, 0, NULL, NULL },
    { "返回上级",                     "Back",                         V060_KIND_ACTION, V060_H_BACK,          0, NULL, NULL },
};

/* Subpage 6: System Diagnostics (28 rows, Dev build only) */
static const V060RowSpec k_dev_rows[] = {
    { "Pool 0", "Pool 0", V060_KIND_INFO, V060_H_DEV_POOL, 0, NULL, NULL },
    { "AF slot / result", "AF slot / result", V060_KIND_INFO, V060_H_DEV_ZSP, 0, NULL, NULL },
    { "AF low / options", "AF low / options", V060_KIND_INFO, V060_H_DEV_ZSP, 0, NULL, NULL },
    { "BHP1 E / P / H", "BHP1 E / P / H", V060_KIND_INFO, V060_H_DEV_ZSP, 0, NULL, NULL },
    { "2A calls", "2A calls", V060_KIND_INFO, V060_H_DEV_STAT, 0, NULL, NULL },
    { "2A LV", "2A LV", V060_KIND_INFO, V060_H_DEV_STAT, 0, NULL, NULL },
    { "2A Still", "2A Still", V060_KIND_INFO, V060_H_DEV_STAT, 0, NULL, NULL },
    { "Last mask", "Last mask", V060_KIND_INFO, V060_H_DEV_STAT, 0, NULL, NULL },
    { "Native ctrl", "Native ctrl", V060_KIND_INFO, V060_H_DEV_STAT, 0, NULL, NULL },
    { "LV OK / page", "LV OK / page", V060_KIND_INFO, V060_H_DEV_HUD, 0, NULL, NULL },
    { "HUD unit / err", "HUD unit / err", V060_KIND_INFO, V060_H_DEV_HUD, 0, NULL, NULL },
    { "Format / LV app", "Format / LV app", V060_KIND_INFO, V060_H_DEV_HUD, 0, NULL, NULL },
    { "Collisions / paints", "Collisions / paints", V060_KIND_INFO, V060_H_DEV_HUD, 0, NULL, NULL },
    { "AT", "AT", V060_KIND_INFO, V060_H_DEV_AT, 0, NULL, NULL },
    { "Press us", "Press us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "Start us", "Start us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "End us", "End us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "A us", "A us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "B us", "B us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "Timer us", "Timer us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "Count us", "Count us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "Op9 us", "Op9 us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "Submit us", "Submit us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "Done us", "Done us", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "Skip", "Skip", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "Error", "Error", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "WAV bytes", "WAV bytes", V060_KIND_INFO, V060_H_COLOR_WIND, 0, NULL, NULL },
    { "返回上级",         "Back",                V060_KIND_ACTION, V060_H_BACK,      0, NULL, NULL },
};

#define ARR_LEN(a) ((unsigned)(sizeof(a) / sizeof((a)[0])))
_Static_assert(ARR_LEN(k_af_rows)       <= V060_NATIVE_ROWS, "W_AF fits FX_NATIVE_ROWS");
_Static_assert(ARR_LEN(k_color_rows)    <= V060_NATIVE_ROWS, "W_COLOR fits FX_NATIVE_ROWS");
_Static_assert(ARR_LEN(k_shoot_rows)    <= V060_NATIVE_ROWS, "W_SHOOT fits FX_NATIVE_ROWS");
_Static_assert(ARR_LEN(k_wireless_rows) <= V060_NATIVE_ROWS, "W_WIRELESS fits FX_NATIVE_ROWS");
_Static_assert(ARR_LEN(k_system_rows)   <= V060_NATIVE_ROWS, "W_SYSTEM fits FX_NATIVE_ROWS");
_Static_assert(ARR_LEN(k_about_rows)    <= V060_NATIVE_ROWS, "W_ABOUT fits FX_NATIVE_ROWS");
_Static_assert(ARR_LEN(k_dev_rows)      <= V060_NATIVE_ROWS, "W_DEV fits FX_NATIVE_ROWS");

const V060RowSpec *v060_home_rows(void) { return k_home_rows; }

unsigned v060_page_row_count(unsigned page_id) {
    switch (page_id) {
    case V060_W_AF:       return ARR_LEN(k_af_rows);
    case V060_W_COLOR:    return ARR_LEN(k_color_rows);
    case V060_W_SHOOT:    return ARR_LEN(k_shoot_rows);
    case V060_W_WIRELESS: return ARR_LEN(k_wireless_rows);
    case V060_W_SYSTEM:   return ARR_LEN(k_system_rows);
    case V060_W_ABOUT:    return ARR_LEN(k_about_rows);
    case V060_W_DEV:      return ARR_LEN(k_dev_rows);
    case V060_HOME_COUNT: return V060_HOME_COUNT;
    default:              return 0u;
    }
}

const V060RowSpec *v060_page_rows(unsigned page_id) {
    switch (page_id) {
    case V060_W_AF:       return k_af_rows;
    case V060_W_COLOR:    return k_color_rows;
    case V060_W_SHOOT:    return k_shoot_rows;
    case V060_W_WIRELESS: return k_wireless_rows;
    case V060_W_SYSTEM:   return k_system_rows;
    case V060_W_ABOUT:    return k_about_rows;
    case V060_W_DEV:      return k_dev_rows;
    case V060_HOME_COUNT: return k_home_rows;
    default:              return NULL;
    }
}
#else
/* Compact 2-byte-per-row descriptor table for Z5II bare-metal PIE (0 relocations,
 * saves ~11.5 KiB RX/rodata by not duplicating wave_pages.inc label strings). */
typedef struct {
    uint8_t kind;
    uint8_t help_id;
} V060RowTiny;

static const V060RowTiny k_tiny_home[V060_HOME_COUNT] = {
    { V060_KIND_LINK,       V060_H_HOME_AF },
    { V060_KIND_LINK,       V060_H_HOME_COLOR },
    { V060_KIND_LINK,       V060_H_HOME_SHOOT },
    { V060_KIND_LINK,       V060_H_HOME_WIRELESS },
    { V060_KIND_LINK,       V060_H_HOME_SYSTEM },
    { V060_KIND_PILL,       V060_H_HOME_SAFE },
    { V060_KIND_LINK_PLAIN, V060_H_HOME_ABOUT },
    { V060_KIND_LINK_PLAIN, V060_H_HOME_DEV },
};
static const V060RowTiny k_tiny_af[] = {
    { V060_KIND_RADIO,  V060_H_AF_SLOT0 },
    { V060_KIND_RADIO,  V060_H_AF_SLOT_PACK },
    { V060_KIND_RADIO,  V060_H_AF_SLOT_PACK },
    { V060_KIND_RADIO,  V060_H_AF_SLOT_PACK },
    { V060_KIND_RADIO,  V060_H_AF_SLOT_PACK },
    { V060_KIND_RADIO,  V060_H_AF_SLOT_PACK },
    { V060_KIND_RADIO,  V060_H_AF_SLOT_PACK },
    { V060_KIND_RADIO,  V060_H_AF_SLOT_PACK },
    { V060_KIND_RADIO,  V060_H_AF_SLOT_PACK },
    { V060_KIND_INFO,   V060_H_AF_STATUS },
    { V060_KIND_PILL,   V060_H_AF_BH02D },
    { V060_KIND_PILL,   V060_H_AF_ICON },
    { V060_KIND_INFO,   V060_H_AF_BHP1 },
    { V060_KIND_ACTION, V060_H_BACK },
};
static const V060RowTiny k_tiny_color[] = {
    { V060_KIND_PILL,   V060_H_COLOR_PREVIEW },
    { V060_KIND_VALUE,  V060_H_COLOR_STOCK },
    { V060_KIND_VALUE,  V060_H_COLOR_STRENGTH },
    { V060_KIND_VALUE,  V060_H_COLOR_TONE },
    { V060_KIND_VALUE,  V060_H_COLOR_WARMTH },
    { V060_KIND_VALUE,  V060_H_COLOR_PC_ENTRY },
    { V060_KIND_PILL,   V060_H_COLOR_HIDE_C20 },
    { V060_KIND_PILL,   V060_H_COLOR_SHORTCUT },
    { V060_KIND_VALUE,  V060_H_COLOR_WIND },
    { V060_KIND_ACTION, V060_H_BACK },
};
static const V060RowTiny k_tiny_shoot[] = {
    { V060_KIND_PILL,   V060_H_SHOOT_BATT },
    { V060_KIND_PILL,   V060_H_SHOOT_FOCAL },
    { V060_KIND_PILL,   V060_H_SHOOT_GRID9 },
    { V060_KIND_VALUE,  V060_H_SHOOT_LONGEXP },
    { V060_KIND_VALUE,  V060_H_SHOOT_FOCUSBOX },
    { V060_KIND_ACTION, V060_H_BACK },
};
static const V060RowTiny k_tiny_wireless[] = {
    { V060_KIND_PILL,   V060_H_WD_POWER },
    { V060_KIND_VALUE,  V060_H_WD_QR },
    { V060_KIND_PILL,   V060_H_WD_P2F },
    { V060_KIND_PILL,   V060_H_WD_RAW },
    { V060_KIND_VALUE,  V060_H_WD_MODE },
    { V060_KIND_INFO,   V060_H_WD_STATUS },
    { V060_KIND_INFO,   V060_H_WD_PROGRESS },
    { V060_KIND_ACTION, V060_H_WD_STOP },
    { V060_KIND_ACTION, V060_H_BACK },
};
static const V060RowTiny k_tiny_system[] = {
    { V060_KIND_PILL,   V060_H_SYS_QWERTY },
    { V060_KIND_PILL,   V060_H_SYS_USBC },
    { V060_KIND_VALUE,  V060_H_SYS_HL_METER },
    { V060_KIND_PILL,   V060_H_SYS_FN3 },
    { V060_KIND_ACTION, V060_H_BACK },
};
static const V060RowTiny k_tiny_about[] = {
    { V060_KIND_INFO,   V060_H_ABOUT_VER },
    { V060_KIND_INFO,   V060_H_ABOUT_BASE },
    { V060_KIND_INFO,   V060_H_ABOUT_MODULES },
    { V060_KIND_INFO,   V060_H_ABOUT_LICENSE },
    { V060_KIND_INFO,   V060_H_ABOUT_REPO },
    { V060_KIND_ACTION, V060_H_BACK },
};
static const V060RowTiny k_tiny_dev[] = {
    { V060_KIND_INFO, V060_H_DEV_POOL },
    { V060_KIND_INFO, V060_H_DEV_ZSP },
    { V060_KIND_INFO, V060_H_DEV_ZSP },
    { V060_KIND_INFO, V060_H_DEV_ZSP },
    { V060_KIND_INFO, V060_H_DEV_STAT },
    { V060_KIND_INFO, V060_H_DEV_STAT },
    { V060_KIND_INFO, V060_H_DEV_STAT },
    { V060_KIND_INFO, V060_H_DEV_STAT },
    { V060_KIND_INFO, V060_H_DEV_STAT },
    { V060_KIND_INFO, V060_H_DEV_HUD },
    { V060_KIND_INFO, V060_H_DEV_HUD },
    { V060_KIND_INFO, V060_H_DEV_HUD },
    { V060_KIND_INFO, V060_H_DEV_HUD },
    { V060_KIND_INFO, V060_H_DEV_AT },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_INFO, V060_H_COLOR_WIND },
    { V060_KIND_ACTION, V060_H_BACK },
};
#define ARR_LEN(a) ((unsigned)(sizeof(a) / sizeof((a)[0])))
static const V060RowTiny *v060_tiny_rows(unsigned page_id, unsigned *out_count) {
    switch (page_id) {
    case V060_W_AF:       *out_count = ARR_LEN(k_tiny_af);       return k_tiny_af;
    case V060_W_COLOR:    *out_count = ARR_LEN(k_tiny_color);    return k_tiny_color;
    case V060_W_SHOOT:    *out_count = ARR_LEN(k_tiny_shoot);    return k_tiny_shoot;
    case V060_W_WIRELESS: *out_count = ARR_LEN(k_tiny_wireless); return k_tiny_wireless;
    case V060_W_SYSTEM:   *out_count = ARR_LEN(k_tiny_system);   return k_tiny_system;
    case V060_W_ABOUT:    *out_count = ARR_LEN(k_tiny_about);    return k_tiny_about;
    case V060_W_DEV:      *out_count = ARR_LEN(k_tiny_dev);      return k_tiny_dev;
    case V060_HOME_COUNT: *out_count = V060_HOME_COUNT;          return k_tiny_home;
    default:              *out_count = 0u;                       return NULL;
    }
}
#endif

/* ============================================================================
 * 4. Native Widget Descriptors & +0U [?] Help Engine
 * ============================================================================ */
uint32_t v060_widget_word4(V060WidgetKind kind) {
    switch (kind) {
    case V060_KIND_PILL:       return V060_W_PILL;
    case V060_KIND_VALUE:      return V060_W_VALUE;
    case V060_KIND_LINK:       return V060_W_LINK;
    case V060_KIND_LINK_PLAIN: return V060_W_LINK_PLAIN;
    case V060_KIND_RADIO:      return V060_W_RADIO;
    case V060_KIND_INFO:       return V060_W_INFO;
    case V060_KIND_ACTION:     return V060_W_ACTION;
    default:                   return V060_W_INFO;
    }
}

uint32_t v060_widget_word5(V060WidgetKind kind) {
    switch (kind) {
    case V060_KIND_PILL:  return 0x1259u;
    case V060_KIND_VALUE:
    case V060_KIND_LINK:
    case V060_KIND_RADIO: return 0x0000u;
    default:              return 0xffffu;
    }
}

uint32_t v060_widget_word7(V060WidgetKind kind) {
    return kind == V060_KIND_RADIO ? 0x00020002u : 0x00040004u;
}

void v060_clear_template_bit80(V060NativeRow *row) {
    if (!row) return;
    row->word[4] &= ~(uint32_t)V060_W_BIT80_MASK;
}

void v060_set_row_help(V060NativeRow *row, uint32_t help_tid) {
    if (!row) return;
    if (help_tid == Z5_C120_HELP_NONE || help_tid < V060_N ||
        help_tid >= V060_N + V060_Z5_SLOTS) {
        row->word[1] = Z5_C120_HELP_NONE;
        row->word[2] = Z5_C120_HELP_NONE;
        return;
    }
    row->word[1] = help_tid;
    row->word[2] = row->word[0];
}

bool v060_append_help_event(V060NativeEvent ev[V060_NATIVE_EVENTS],
                            unsigned terminal_index,
                            uintptr_t cond_fn) {
    if (!ev || !cond_fn || terminal_index >= V060_NATIVE_EVENTS) return false;
    /* Find actual 1015 terminal slot starting from terminal_index */
    unsigned pos = terminal_index;
    while (pos < V060_NATIVE_EVENTS) {
        uint32_t code = (uint32_t)(ev[pos].event & 0xffffu);
        if (code == Z5_C120_EV_HELP) {
            ev[pos] = (V060NativeEvent){
                Z5_C120_EV_HELP, Z5_C120_HELP_CB_NOP, cond_fn, Z5_C120_HELP_PAGE_ID
            };
            return true;
        }
        if (code == Z5_C120_NAV_TERMINAL) break;
        ++pos;
    }
    if (pos + 1u >= V060_NATIVE_EVENTS) return false;
    ev[pos + 1u] = ev[pos];
    ev[pos] = (V060NativeEvent){
        Z5_C120_EV_HELP, Z5_C120_HELP_CB_NOP, cond_fn, Z5_C120_HELP_PAGE_ID
    };
    return true;
}

void v060_apply_page_descriptors(V060NativeRow *rows,
                                 V060NativeEvent (*handlers)[V060_NATIVE_EVENTS],
                                 unsigned page_id,
                                 unsigned count,
                                 unsigned terminal_index,
                                 uintptr_t cond_fn) {
#ifdef Z5_M1
    unsigned spec_count = 0u;
    const V060RowTiny *spec = v060_tiny_rows(page_id, &spec_count);
    if (!rows || !spec || count > spec_count) return;
    for (unsigned i = 0; i < count; ++i) {
        V060WidgetKind k = (V060WidgetKind)spec[i].kind;
        v060_clear_template_bit80(&rows[i]);
        rows[i].word[4] = v060_widget_word4(k);
        rows[i].word[5] = v060_widget_word5(k);
        rows[i].word[7] = v060_widget_word7(k);
        uint32_t help_tid = V060_LABEL_HELP_BASE + (uint32_t)spec[i].help_id;
        v060_set_row_help(&rows[i], help_tid);
        if (handlers)
            (void)v060_append_help_event(handlers[i], terminal_index, cond_fn);
    }
#else
    const V060RowSpec *spec = v060_page_rows(page_id);
    unsigned spec_count = v060_page_row_count(page_id);
    if (!rows || !spec || count > spec_count) return;
    for (unsigned i = 0; i < count; ++i) {
        v060_clear_template_bit80(&rows[i]);
        rows[i].word[4] = v060_widget_word4(spec[i].kind);
        rows[i].word[5] = v060_widget_word5(spec[i].kind);
        rows[i].word[7] = v060_widget_word7(spec[i].kind);
        uint32_t help_tid = V060_LABEL_HELP_BASE + (uint32_t)spec[i].help_id;
        v060_set_row_help(&rows[i], help_tid);
        if (handlers)
            (void)v060_append_help_event(handlers[i], terminal_index, cond_fn);
    }
#endif
}

bool v060_row_is_gray(unsigned page_id, unsigned row_idx, const V060State *st) {
    if (!st) return false;
    if (page_id == V060_W_AF) {
        if (row_idx >= 1u && row_idx <= 8u) return !st->af_slot_present[row_idx];
        return row_idx == 9u || row_idx == 12u;
    }
    if (page_id == V060_W_COLOR) {
        if (row_idx == 1u) return st->emu_stock_count == 0u;
        if (row_idx >= 2u && row_idx <= 5u) return !st->emu_live_preview;
        return false;
    }
    if (page_id == V060_W_WIRELESS) {
        if (row_idx == 1u) return !st->wd_running || !st->wd_wifi_ready;
        if (row_idx == 5u || row_idx == 6u) return true;
        if (row_idx == 7u) return !st->wd_running;
        return false;
    }
    if (page_id == V060_W_ABOUT) return row_idx < 5u;
    if (page_id == V060_W_DEV) return row_idx < 27u;
    return false;
}

bool v060_row_id_skips_global_gray_table(uint32_t row_id) {
    /* Mirrors Z5II C120 0x403bcbec: (row_id - 0x27f2) > 0x2318 -> skip 0xa0340fe00 */
    return (uint32_t)(row_id - Z5_C120_STOCK_GRAY_MIN) >
           (uint32_t)(Z5_C120_STOCK_GRAY_MAX - Z5_C120_STOCK_GRAY_MIN);
}

bool v060_help_resolve(int32_t language,
                       int32_t text_id,
                       bool active,
                       const uint16_t **out_ptr,
                       uint32_t *out_bytes) {
    static const uint16_t blank[1] = { 0u };
    if (text_id < (int32_t)V060_LABEL_HELP_BASE ||
        text_id >= (int32_t)V060_LABEL_TOTAL_END)
        return false;
    if (!active) {
        if (out_ptr) *out_ptr = blank;
        if (out_bytes) *out_bytes = 0u;
        return true;
    }
    const V060HelpEntry *e = &k_help_table[(unsigned)(text_id - (int32_t)V060_LABEL_HELP_BASE)];
    if (language == 8 && v060_font_online()) {
        if (out_ptr) *out_ptr = e->zh;
        if (out_bytes) *out_bytes = e->zh_bytes;
        return true;
    }
    if (out_ptr) *out_ptr = e->en;
    if (out_bytes) *out_bytes = e->en_len;
    return true;
}

uint32_t v060_help_cond(const V060NativePage *cur,
                        const V060NativePage *slot_main,
                        const V060NativePage *slot_hello,
                        bool stopped,
                        uint32_t (*stock_cond)(void)) {
    if (stopped || !cur || (cur != slot_main && cur != slot_hello)) return 0u;
    const V060NativeDescriptor *d = (const V060NativeDescriptor *)cur->descriptor;
    if (!d || !d->rows) return 0u;
    uint32_t idx = v060_page_row_index(cur);
    if (idx >= d->count) return 0u;
    uint32_t help_tid = ((const V060NativeRow *)d->rows)[idx].word[1];
    if (help_tid == Z5_C120_HELP_NONE) return 0u;
    return stock_cond ? stock_cond() : 1u;
}

bool v060_dormant_blocks_unpublish(const V060NativePage *cur,
                                   const V060NativePage *slot_setup,
                                   const V060NativePage *slot_main,
                                   const V060NativePage *slot_hello,
                                   const V060NativePage *slot_help) {
    return cur == slot_setup || cur == slot_main ||
           cur == slot_hello || cur == slot_help;
}

uint32_t v060_estimate_arena_bytes(uint32_t v053_measured_arena,
                                   uint32_t v053_dynamic_slots) {
    /* Each dynamic slot adds:
     *   z5_dynamic_text (~48 B) + halves[3 * 48 * 2 = 288 B] + loan (8 B) = 344 B.
     * Static .rodata Help slots add 0 B to Resources and 0 B to ui->bank
     * (ui->bank already reserves Z5_SLOTS = 256 font/attr entries!). */
    const uint32_t dyn_now = V060_LABEL_DYN_END - V060_N;
    if (dyn_now <= v053_dynamic_slots) return v053_measured_arena;
    return v053_measured_arena + (dyn_now - v053_dynamic_slots) * 344u;
}
