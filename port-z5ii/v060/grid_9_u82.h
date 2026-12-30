#ifndef KONESTRA_GRID_9_U82_H
#define KONESTRA_GRID_9_U82_H

#include <stddef.h>
#include <stdint.h>

/*
 * Konestra-Z5II Wave 2 — +1U (U82 ONLY, U83 = 0) RAM-Only Stock 9-Grid Unlock
 * Target: Nikon Z5II C 1.20 (C 1.20 ROM verified)
 *
 * Site budget (6 sites total, +1U vs Wave 1):
 *   U71 (reused from Wave 1, +0U):
 *     0x4047B0D4  geometry grid prop read (BL 0x403F8D44)
 *     0x4047B5A0  grid visibility prop read (BL 0x403F8D44)
 *   U82 (+1U NEW):
 *     0x40526EEC  d16 photo parent summary
 *     0x40529954  g17 video parent summary
 *     0x4052D690  shared preview image lookup (eliminates 5 U83 callers)
 *     0x4052D708  shared title ID lookup (eliminates 5 U83 callers)
 *   U83: 0 sites! (0x40535D18 / 0x4053BCCC have 0 direct callers; 0x40532D18
 *        Video_populate is replaced cleanly in RAM via menu+0x28 vtable.)
 */

#define GRID9_COUNT 9u
#define GRID9_OFF 0xFFu

/* Verified Z5II C 1.20 C 1.20 ROM constants */
#define GRID9_PROP_PHOTO_D16     0x02001801u
#define GRID9_PROP_VIDEO_G17     0x02001869u
#define GRID9_PAGE_PHOTO         0x01CCu
#define GRID9_PAGE_VIDEO         0x021Fu
#define GRID9_DESC_PHOTO_VA      0x44A3F0F0ULL
#define GRID9_DESC_VIDEO_VA      0x44A40AE0ULL
#define GRID9_STR_90PCT_VA       0x42A06E71ULL
#define GRID9_PREVIEW_WIDGET_ID  0x08DDu
#define GRID9_TITLE_WIDGET_ID    0x08D4u
#define GRID9_DYNAMIC_90_SLOT    0x3Bu
#define GRID9_DYNAMIC_90_STYLE   0x25u
#define GRID9_ROW_BYTES          44u
#define GRID9_ACTIONS_PER_ROW    16u
#define GRID9_ACTION_BYTES       32u

/* Verified NOR unit numbers ((VA - 0x40000000) >> 16) */
#define GRID9_UNIT_U71           71u
#define GRID9_UNIT_U82           82u
#define GRID9_U83_SITE_COUNT     0u

/* Synthetic extended control IDs (guaranteed absent from stock ROM tables) */
#define GRID9_EXT_PHOTO_BASE     0x3F00u
#define GRID9_EXT_VIDEO_BASE     0x3F10u

typedef enum {
    GRID9_MODE_PHOTO = 0,
    GRID9_MODE_VIDEO = 1
} Grid9Mode;

typedef struct {
    uint8_t value;              /* Stock enum 0..8 */
    uint16_t photo_ctrl_id;     /* Stock 0x3282..0x3286 or synthetic 0x3F0x */
    uint16_t video_ctrl_id;     /* Stock 0x3288..0x328E or synthetic 0x3F1x */
    uint16_t photo_preview_id;  /* Stock 360x240 PNG resource ID in U792 */
    uint16_t video_preview_id;  /* Stock 360x240 PNG resource ID in U792 */
    uint16_t title_id;          /* Stock multi-language title string ID */
    uint8_t stock_in_photo;     /* 1 if present in stock 5-row d16 */
    uint8_t stock_in_video;     /* 1 if present in stock 7-row g17 */
} Grid9Entry;

/* Mirror of stock Z5II menu descriptor (+0x10 rows, +0x18 actions, +0x20 count|flags) */
typedef struct {
    uint8_t head[0x10];
    uint64_t rows_ptr;
    uint64_t actions_ptr;
    uint32_t count_and_flags;   /* low u16 = row count, high u16 = stock flags (0x01E8) */
    uint32_t reserved;
} Grid9MenuDesc;

/* Mirror of stock Z5II menu object fields accessed by populate/preview/title */
typedef struct {
    uint64_t vtable_ptr;        /* menu+0x28 in firmware */
    uint64_t list_obj;          /* menu+0x48 (x19+72) */
    uint64_t rows_ptr;          /* menu+0x50 (x19+80) */
    uint16_t top_index;         /* menu+0x32 (x19+50) */
    uint16_t cursor_index;      /* menu+0x58 (x19+88) */
    uint16_t page_id;           /* 0x01CC or 0x021F */
    uint16_t reserved;
} Grid9MenuObj;

typedef struct {
    uint64_t orig_vtable;
    uint64_t orig_rows_ptr;
    uint64_t orig_actions_ptr;
    uint32_t orig_count_flags;
    uint32_t saved;
} Grid9Backup;

/* Host/firmware callback table for RAM Video_populate & U82 hooks */
typedef struct {
    uint32_t (*prop_get)(uint32_t prop_id);
    int (*prop_set)(uint32_t prop_id, uint32_t value); /* NEVER called for extended values! */
    int (*is_touch_active)(void);                      /* 0x403B89FC */
    void (*set_focus)(Grid9MenuObj *menu, uint32_t ctrl_id);         /* 0x403BA890 */
    void (*set_check)(Grid9MenuObj *menu, uint32_t ctrl_id, int on); /* 0x403BA900 */
    void *(*get_list_row)(uint64_t list_obj, uint32_t kind, uint32_t idx); /* 0x403A280C */
    void (*set_dyn_text)(uint64_t cstr_va, uint32_t slot, uint32_t style); /* 0x403FF600 */
    void (*bind_row_slot)(void *row, uint32_t kind, uint32_t slot);        /* 0x40402FC0 */
    void (*refresh_row)(void *row, uint32_t arg);                          /* 0x40402FE0 */
    void *(*find_widget)(Grid9MenuObj *menu, uint32_t widget_id);          /* 0x403A71AC */
    void (*set_widget_attr)(void *widget, uint32_t key, uint32_t val);     /* 0x40403030 */
    void (*apply_preview)(void *widget, uint16_t res_id);                  /* 0x40403228 */
    void (*apply_title)(Grid9MenuObj *menu, uint32_t widget_id, uint16_t title_id);
    void (*apply_summary)(uint32_t parent_prop, uint16_t title_id);        /* 0x40392D14 */
} Grid9Callbacks;

typedef struct {
    uint8_t enabled;            /* 1 = active 9-grid unlock, 0 = stock passthrough */
    uint8_t published;          /* 1 = RAM pointers currently live on descriptors */
    uint8_t safe_mode_locked;   /* 1 = latched off due to Safe Mode / hot-eject */
    uint8_t dirty_cfg;          /* 1 = SD GRID.CFG needs flush */
    uint8_t photo_sel;          /* 0..8 or GRID9_OFF (defer to stock) */
    uint8_t video_sel;          /* 0..8 or GRID9_OFF (defer to stock) */
    uint16_t reserved;

    Grid9Backup photo_bak;
    Grid9Backup video_bak;

    /* RAM-cloned 9-row menu descriptors (zero SNOR writes) */
    uint8_t photo_rows[GRID9_COUNT][GRID9_ROW_BYTES];
    uint8_t video_rows[GRID9_COUNT][GRID9_ROW_BYTES];
    uint64_t photo_actions[GRID9_COUNT];
    uint64_t video_actions[GRID9_COUNT];
    uint64_t ram_vtable[5];
} Grid9State;

/* Static catalog lookup */
const Grid9Entry *grid9_catalog(void);
const Grid9Entry *grid9_entry_by_value(uint8_t value);
int grid9_ctrl_to_value(Grid9Mode mode, uint16_t ctrl_id);
uint16_t grid9_value_to_ctrl(Grid9Mode mode, uint8_t value);

/* Lifecycle: zero SNOR writes, clean revert on hot-eject / Safe Mode */
int grid9_init(Grid9State *st);
int grid9_publish(Grid9State *st,
                  Grid9MenuObj *photo_menu, Grid9MenuDesc *photo_desc,
                  Grid9MenuObj *video_menu, Grid9MenuDesc *video_desc);
int grid9_unpublish(Grid9State *st,
                    Grid9MenuObj *photo_menu, Grid9MenuDesc *photo_desc,
                    Grid9MenuObj *video_menu, Grid9MenuDesc *video_desc);
int grid9_emergency_revert(Grid9State *st,
                           Grid9MenuObj *photo_menu, Grid9MenuDesc *photo_desc,
                           Grid9MenuObj *video_menu, Grid9MenuDesc *video_desc);

/* U71 reused hook: geometry / visibility prop read (0x4047B0D4, 0x4047B5A0) */
uint32_t grid9_hook_u71_prop_read(const Grid9State *st, uint32_t prop_id, uint32_t stock_val);

/* U82 hooks (+1U only): preview (0x4052D690), title (0x4052D708), parent summary (0x40526EEC/9954) */
int grid9_hook_u82_preview(const Grid9State *st, const Grid9MenuObj *menu,
                           void *widget, const Grid9Callbacks *cb, uint16_t *out_res_id);
int grid9_hook_u82_title(const Grid9State *st, Grid9MenuObj *menu,
                         uint32_t widget_id, const Grid9Callbacks *cb, uint16_t *out_title_id);
int grid9_hook_u82_parent_summary(const Grid9State *st, uint32_t prop_id,
                                  uint32_t stock_val, const Grid9Callbacks *cb, uint16_t *out_title_id);

/* RAM callbacks (replacing U83 completely -> U83 = 0 sites) */
int grid9_ram_activate(Grid9State *st, Grid9Mode mode, uint16_t ctrl_id,
                       const Grid9Callbacks *cb, int *stock_setter_called);
int grid9_ram_video_populate(const Grid9State *st, Grid9MenuObj *video_menu,
                             const Grid9Callbacks *cb, int *bound_90pct_row_idx);

/* SD GRID.CFG text persistence ("<0|1> <photo> <video>\r\n") */
int grid9_cfg_format(const Grid9State *st, char *buf, size_t cap);
int grid9_cfg_parse(Grid9State *st, const char *buf, size_t len);

#endif /* KONESTRA_GRID_9_U82_H */
