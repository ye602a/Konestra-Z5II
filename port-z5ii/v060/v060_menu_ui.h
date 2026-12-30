/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* v0.6.0 Default Menu IA, Widget Standard & +0U Native [?] Help API. */
#ifndef V060_MENU_UI_H
#define V060_MENU_UI_H

#include "v060_menu_abi.h"

/* Home pages (ZUI_MAIN) */
enum V060HomePage {
    V060_W_AF = 0,
    V060_W_COLOR,
    V060_W_SHOOT,
    V060_W_WIRELESS,
    V060_W_SYSTEM,
    V060_W_SAFE,
    V060_W_ABOUT,
    V060_W_DEV,       /* Compiled under #ifdef Z5_DEV in production; audited here too */
    V060_HOME_COUNT,
    V060_HOME_RELEASE_COUNT = V060_W_DEV,
};

/* Widget semantic kind (strictly mapped to Nikon C120 word[4]) */
typedef enum {
    V060_KIND_PILL = 0,   /* Boolean ONLY: native ON/OFF toggle pill (0 text "开/关") */
    V060_KIND_VALUE,      /* Multi-choice / stepped / trigger status in right column */
    V060_KIND_LINK,       /* Home submenu entry with right-aligned live summary + '>' */
    V060_KIND_LINK_PLAIN, /* Submenu entry with '>' chevron only */
    V060_KIND_RADIO,      /* Mutually exclusive radio slot with yellow checkmark */
    V060_KIND_INFO,       /* Read-only status/telemetry/about row (optionally grayed) */
    V060_KIND_ACTION,     /* Executable leaf action or Back row */
} V060WidgetKind;

/* Enumerate all static .rodata [?] Help IDs */
enum V060HelpId {
#define V060_HELP(name, zh, en) V060_H_##name,
#include "v060_menu_help.inc"
#undef V060_HELP
    V060_HELP_COUNT
};

/* Slot ID layout inside Z5_SLOTS (256) starting at N = 3015 */
enum V060TextSlots {
    V060_N              = V060_STOCK_TEXTS, /* 3015 */
    V060_LABEL_MAIN     = V060_N,           /* +0 */
    V060_LABEL_BACK,                        /* +1 */
    V060_LABEL_HUD,                         /* +2 */
    V060_LABEL_SETTINGS,                    /* +3 */
    V060_LABEL_FIRST,                       /* +4 .. +11 (8 modules) */
    V060_LABEL_ROW      = V060_LABEL_FIRST + 8,           /* +12 .. +45 (34 rows) */
    V060_LABEL_VALUE    = V060_LABEL_ROW + V060_NATIVE_ROWS,   /* +46 .. +79 (34 values) */
    V060_LABEL_HOME     = V060_LABEL_VALUE + V060_NATIVE_ROWS, /* +80 .. +87 (8 home) */
    V060_LABEL_AF_VAL   = V060_LABEL_HOME + V060_HOME_COUNT,   /* +88 */
    V060_LABEL_FILM_VAL,                    /* +89 */
    V060_LABEL_SHOOT_VAL,                   /* +90 */
    V060_LABEL_WD_VAL,                      /* +91 */
    V060_LABEL_SYS_VAL,                     /* +92 */
    V060_LABEL_DYN_END,                     /* +93 dynamic slots total! */

    /* Static immutable .rodata UTF-16LE Help IDs: 0 B Resources RAM! */
    V060_LABEL_HELP_BASE = V060_LABEL_DYN_END,
    V060_LABEL_TOTAL_END = V060_LABEL_HELP_BASE + V060_HELP_COUNT,
};

_Static_assert(V060_LABEL_DYN_END - V060_N == 93u, "Exact dynamic slot budget = 93");
_Static_assert(V060_LABEL_TOTAL_END - V060_N <= V060_Z5_SLOTS, "Must fit inside Z5_SLOTS=256");

/* Declarative row specification for v0.6.0 IA & automated audits */
typedef struct {
    const char *label_zh;
    const char *label_en;
    V060WidgetKind kind;
    uint16_t help_id; /* V060HelpId */
    uint8_t value_count;
    const char *const *values_zh;
    const char *const *values_en;
} V060RowSpec;

/* Runtime mock/state snapshot for gray-dependency & summary evaluation */
typedef struct {
    bool safe_mode;
    bool af_bh02d;
    bool af_wolf_icon;
    uint8_t af_active_slot;     /* 0..8 */
    uint8_t af_slot_present[9]; /* 1 if valid .ZSP installed */

    bool emu_live_preview;
    bool emu_hide_c20;
    uint8_t emu_stock_count;
    uint8_t emu_stock_idx;
    uint8_t emu_strength_idx;   /* 0..5: 100..0% */
    uint8_t emu_tone_idx;       /* 0..3 */
    uint8_t emu_warmth_idx;     /* 0..4 */
    uint8_t emu_pc_entry_idx;   /* 0..2: Dedicated / C1-C9 / Neutral */
    uint8_t emu_halation_idx;   /* 0..3: Off / Subtle / Medium / Strong */
    uint8_t emu_grain_idx;      /* 0..3: Off / Fine / Medium / Coarse */
    uint8_t emu_date_idx;       /* 0..2: Off / 'YY MM DD / YYYY.MM.DD */
    uint8_t emu_wav_idx;        /* 0..2: Off / Mechanical / Film Wind */

    bool shoot_batt_hud;
    bool shoot_focal_hud;
    uint8_t shoot_guides_idx;   /* 0..3 */
    bool shoot_grid9;
    uint8_t shoot_longexp_idx;  /* 0..4: Off / 2B Dark / 2B Astro / 2C Dark / 2C Astro */
    uint8_t shoot_focusbox_idx; /* 0..2: Stock / White / Cyan */

    bool wd_running;
    bool wd_wifi_ready;
    bool wd_p2f;
    bool wd_prefer_raw;
    uint8_t wd_mode_idx;        /* 0..2: Auto / AP / Portal */

    bool sys_qwerty;
    bool sys_usbc_unlock;
    bool sys_no_dx_crop;
    uint8_t sys_hl_meter_idx;   /* 0..8: 0, +0.5..+2.0, -2.0..-0.5 EV */
    bool sys_fn3;
} V060State;

/* Query page tables */
unsigned v060_page_row_count(unsigned page_id);
const V060RowSpec *v060_page_rows(unsigned page_id);
const V060RowSpec *v060_home_rows(void);

/* Native [?] Help & Widget wiring (clean-room +0U pure-SD logic) */
uint32_t v060_widget_word4(V060WidgetKind kind);
uint32_t v060_widget_word5(V060WidgetKind kind);
uint32_t v060_widget_word7(V060WidgetKind kind);

void v060_clear_template_bit80(V060NativeRow *row);
void v060_set_row_help(V060NativeRow *row, uint32_t help_tid);
bool v060_append_help_event(V060NativeEvent ev[V060_NATIVE_EVENTS],
                            unsigned terminal_index,
                            uintptr_t cond_fn);
void v060_apply_page_descriptors(V060NativeRow *rows,
                                 V060NativeEvent (*handlers)[V060_NATIVE_EVENTS],
                                 unsigned page_id,
                                 unsigned count,
                                 unsigned terminal_index,
                                 uintptr_t cond_fn);

/* Runtime gray/disabled evaluator (dependent rows stay [?] help-readable!) */
bool v060_row_is_gray(unsigned page_id, unsigned row_idx, const V060State *st);

/* Safe private-ID wrapper before calling Z5II C120 0x403bcb68 */
bool v060_row_id_skips_global_gray_table(uint32_t row_id);

/* Static .rodata UTF-16LE Help text resolver (0 B Resources RAM) */
bool v060_help_resolve(int32_t language,
                       int32_t text_id,
                       bool active,
                       const uint16_t **out_ptr,
                       uint32_t *out_bytes);

/* Runtime '?' key condition helper (called by event 0x2dc) */
uint32_t v060_help_cond(const V060NativePage *cur,
                        const V060NativePage *slot_main,
                        const V060NativePage *slot_hello,
                        bool stopped,
                        uint32_t (*stock_cond)(void));

/* Hot-eject dormancy guard (explicitly blocks teardown while Page 7 is open!) */
bool v060_dormant_blocks_unpublish(const V060NativePage *cur,
                                   const V060NativePage *slot_setup,
                                   const V060NativePage *slot_main,
                                   const V060NativePage *slot_hello,
                                   const V060NativePage *slot_help);

/* Exact Resources RAM arena estimator (verifies < 250,000 B budget) */
uint32_t v060_estimate_arena_bytes(uint32_t v053_measured_arena,
                                   uint32_t v053_dynamic_slots);

#endif /* V060_MENU_UI_H */
