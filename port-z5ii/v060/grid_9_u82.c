#include "grid_9_u82.h"

/*
 * Stock 9 composition grids verified against Z5II C 1.20 C 1.20 ROM:
 *   0x429E49F0 (12 icon pairs -> U792 360x240 PNGs)
 *   0x429E4A50 / 0x429E3C50 (multi-language title IDs)
 *   0x44A3F0F0 (d16 photo 5 rows) / 0x44A40AE0 (g17 video 7 rows)
 */
static const Grid9Entry k_catalog[GRID9_COUNT] = {
    /* val, photo_ctrl,          video_ctrl,          photo_img, video_img, title,  p_stk, v_stk */
    { 0u, 0x3282u,               0x3288u,               0x12EBu,   0x135Bu,   0x06CDu, 1u, 1u }, /* 3x3 */
    { 1u, 0x3283u,               0x3289u,               0x12EDu,   0x135Au,   0x06CEu, 1u, 1u }, /* 4x4 */
    { 2u, GRID9_EXT_PHOTO_BASE+2,0x328Au,               0x12E8u,   0x12E8u,   0x0706u, 0u, 1u }, /* 2.35:1 */
    { 3u, GRID9_EXT_PHOTO_BASE+3,0x328Bu,               0x12E6u,   0x12E6u,   0x0707u, 0u, 1u }, /* 1.85:1 */
    { 4u, 0x3284u,               GRID9_EXT_VIDEO_BASE+4,0x12EAu,   0x12EAu,   0x06CFu, 1u, 0u }, /* 5:4 */
    { 5u, GRID9_EXT_PHOTO_BASE+5,0x328Cu,               0x12E9u,   0x12E9u,   0x0708u, 0u, 1u }, /* 4:3 */
    { 6u, 0x3285u,               0x328Du,               0x12E7u,   0x135Cu,   0x06D0u, 1u, 1u }, /* 1:1 */
    { 7u, 0x3286u,               GRID9_EXT_VIDEO_BASE+7,0x12ECu,   0x12ECu,   0x06D1u, 1u, 0u }, /* 16:9 */
    { 8u, GRID9_EXT_PHOTO_BASE+8,0x328Eu,               0x12EEu,   0x12EEu,   0x0709u, 0u, 1u }  /* 90% */
};

static void zero_mem(void *dst, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) {
        p[i] = 0u;
    }
}

static void write_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

const Grid9Entry *grid9_catalog(void) {
    return k_catalog;
}

const Grid9Entry *grid9_entry_by_value(uint8_t value) {
    if (value >= GRID9_COUNT) {
        return NULL;
    }
    return &k_catalog[value];
}

int grid9_ctrl_to_value(Grid9Mode mode, uint16_t ctrl_id) {
    for (uint32_t i = 0; i < GRID9_COUNT; i++) {
        uint16_t id = (mode == GRID9_MODE_PHOTO)
            ? k_catalog[i].photo_ctrl_id
            : k_catalog[i].video_ctrl_id;
        if (id == ctrl_id) {
            return (int)k_catalog[i].value;
        }
    }
    return -1;
}

uint16_t grid9_value_to_ctrl(Grid9Mode mode, uint8_t value) {
    if (value >= GRID9_COUNT) {
        return (mode == GRID9_MODE_PHOTO) ? k_catalog[0].photo_ctrl_id : k_catalog[0].video_ctrl_id;
    }
    return (mode == GRID9_MODE_PHOTO)
        ? k_catalog[value].photo_ctrl_id
        : k_catalog[value].video_ctrl_id;
}

static void build_ram_rows(Grid9State *st) {
    zero_mem(st->photo_rows, sizeof(st->photo_rows));
    zero_mem(st->video_rows, sizeof(st->video_rows));
    for (uint32_t i = 0; i < GRID9_COUNT; i++) {
        /* Stock Z5II 44-byte row layout stores control ID at row+0x18 */
        write_u16_le(&st->photo_rows[i][0x18], k_catalog[i].photo_ctrl_id);
        write_u16_le(&st->video_rows[i][0x18], k_catalog[i].video_ctrl_id);
        st->photo_actions[i] = (uint64_t)(uintptr_t)&st->photo_rows[i][0];
        st->video_actions[i] = (uint64_t)(uintptr_t)&st->video_rows[i][0];
    }
    /* RAM vtable slot 0 = populate tag, slot 1 = activate tag */
    st->ram_vtable[0] = 0xCAFE0001ULL;
    st->ram_vtable[1] = 0xCAFE0002ULL;
    st->ram_vtable[2] = 0u;
    st->ram_vtable[3] = 0u;
    st->ram_vtable[4] = 0u;
}

int grid9_init(Grid9State *st) {
    if (!st) {
        return 0;
    }
    zero_mem(st, sizeof(*st));
    st->enabled = 1u;
    st->photo_sel = GRID9_OFF;
    st->video_sel = GRID9_OFF;
    build_ram_rows(st);
    return 1;
}

int grid9_publish(Grid9State *st,
                  Grid9MenuObj *photo_menu, Grid9MenuDesc *photo_desc,
                  Grid9MenuObj *video_menu, Grid9MenuDesc *video_desc) {
    if (!st || !photo_menu || !photo_desc || !video_menu || !video_desc) {
        return 0;
    }
    if (st->safe_mode_locked || !st->enabled) {
        return 0;
    }
    if (st->published) {
        return 1;
    }
    if (photo_menu->page_id != GRID9_PAGE_PHOTO || video_menu->page_id != GRID9_PAGE_VIDEO) {
        return 0;
    }

    /* Backup exact stock ROM pointers and high-half flags (0x01E8) */
    st->photo_bak.orig_vtable = photo_menu->vtable_ptr;
    st->photo_bak.orig_rows_ptr = photo_desc->rows_ptr;
    st->photo_bak.orig_actions_ptr = photo_desc->actions_ptr;
    st->photo_bak.orig_count_flags = photo_desc->count_and_flags;
    st->photo_bak.saved = 1u;

    st->video_bak.orig_vtable = video_menu->vtable_ptr;
    st->video_bak.orig_rows_ptr = video_desc->rows_ptr;
    st->video_bak.orig_actions_ptr = video_desc->actions_ptr;
    st->video_bak.orig_count_flags = video_desc->count_and_flags;
    st->video_bak.saved = 1u;

    /* Swap only RAM pointers — zero SNOR/ROM writes */
    photo_menu->vtable_ptr = (uint64_t)(uintptr_t)st->ram_vtable;
    photo_menu->rows_ptr = (uint64_t)(uintptr_t)st->photo_rows;
    photo_desc->rows_ptr = (uint64_t)(uintptr_t)st->photo_rows;
    photo_desc->actions_ptr = (uint64_t)(uintptr_t)st->photo_actions;
    photo_desc->count_and_flags = (st->photo_bak.orig_count_flags & 0xFFFF0000u) | GRID9_COUNT;

    video_menu->vtable_ptr = (uint64_t)(uintptr_t)st->ram_vtable;
    video_menu->rows_ptr = (uint64_t)(uintptr_t)st->video_rows;
    video_desc->rows_ptr = (uint64_t)(uintptr_t)st->video_rows;
    video_desc->actions_ptr = (uint64_t)(uintptr_t)st->video_actions;
    video_desc->count_and_flags = (st->video_bak.orig_count_flags & 0xFFFF0000u) | GRID9_COUNT;

    st->published = 1u;
    return 1;
}

int grid9_unpublish(Grid9State *st,
                    Grid9MenuObj *photo_menu, Grid9MenuDesc *photo_desc,
                    Grid9MenuObj *video_menu, Grid9MenuDesc *video_desc) {
    if (!st) {
        return 0;
    }
    if (st->published) {
        if (photo_menu && photo_desc && st->photo_bak.saved) {
            photo_menu->vtable_ptr = st->photo_bak.orig_vtable;
            photo_menu->rows_ptr = st->photo_bak.orig_rows_ptr;
            photo_desc->rows_ptr = st->photo_bak.orig_rows_ptr;
            photo_desc->actions_ptr = st->photo_bak.orig_actions_ptr;
            photo_desc->count_and_flags = st->photo_bak.orig_count_flags;
        }
        if (video_menu && video_desc && st->video_bak.saved) {
            video_menu->vtable_ptr = st->video_bak.orig_vtable;
            video_menu->rows_ptr = st->video_bak.orig_rows_ptr;
            video_desc->rows_ptr = st->video_bak.orig_rows_ptr;
            video_desc->actions_ptr = st->video_bak.orig_actions_ptr;
            video_desc->count_and_flags = st->video_bak.orig_count_flags;
        }
        st->published = 0u;
    }
    st->photo_sel = GRID9_OFF;
    st->video_sel = GRID9_OFF;
    return 1;
}

int grid9_emergency_revert(Grid9State *st,
                           Grid9MenuObj *photo_menu, Grid9MenuDesc *photo_desc,
                           Grid9MenuObj *video_menu, Grid9MenuDesc *video_desc) {
    if (!st) {
        return 0;
    }
    st->enabled = 0u;
    st->safe_mode_locked = 1u;
    st->dirty_cfg = 0u; /* Never overwrite SD GRID.CFG on hot-eject / Safe Mode */
    return grid9_unpublish(st, photo_menu, photo_desc, video_menu, video_desc);
}

uint32_t grid9_hook_u71_prop_read(const Grid9State *st, uint32_t prop_id, uint32_t stock_val) {
    if (!st || !st->enabled || st->safe_mode_locked) {
        return stock_val;
    }
    if (prop_id == GRID9_PROP_PHOTO_D16 && st->photo_sel < GRID9_COUNT) {
        return (uint32_t)st->photo_sel;
    }
    if (prop_id == GRID9_PROP_VIDEO_G17 && st->video_sel < GRID9_COUNT) {
        return (uint32_t)st->video_sel;
    }
    return stock_val;
}

static int menu_focused_entry(const Grid9MenuObj *menu, Grid9Mode *out_mode, const Grid9Entry **out_entry) {
    if (!menu || !menu->rows_ptr) {
        return 0;
    }
    Grid9Mode mode;
    if (menu->page_id == GRID9_PAGE_PHOTO) {
        mode = GRID9_MODE_PHOTO;
    } else if (menu->page_id == GRID9_PAGE_VIDEO) {
        mode = GRID9_MODE_VIDEO;
    } else {
        return 0;
    }
    uint32_t idx = (uint32_t)menu->top_index + (uint32_t)menu->cursor_index;
    if (idx >= GRID9_COUNT) {
        return 0;
    }
    const uint8_t *rows = (const uint8_t *)(uintptr_t)menu->rows_ptr;
    uint16_t ctrl_id = read_u16_le(rows + idx * GRID9_ROW_BYTES + 0x18u);
    int val = grid9_ctrl_to_value(mode, ctrl_id);
    if (val < 0) {
        return 0;
    }
    *out_mode = mode;
    *out_entry = &k_catalog[val];
    return 1;
}

int grid9_hook_u82_preview(const Grid9State *st, const Grid9MenuObj *menu,
                           void *widget, const Grid9Callbacks *cb, uint16_t *out_res_id) {
    if (!st || !st->enabled || st->safe_mode_locked || !menu) {
        return 0;
    }
    Grid9Mode mode;
    const Grid9Entry *entry = NULL;
    if (!menu_focused_entry(menu, &mode, &entry)) {
        return 0;
    }
    uint16_t res_id = (mode == GRID9_MODE_PHOTO) ? entry->photo_preview_id : entry->video_preview_id;
    if (out_res_id) {
        *out_res_id = res_id;
    }
    if (cb && cb->apply_preview) {
        cb->apply_preview(widget, res_id);
    }
    return 1;
}

int grid9_hook_u82_title(const Grid9State *st, Grid9MenuObj *menu,
                         uint32_t widget_id, const Grid9Callbacks *cb, uint16_t *out_title_id) {
    if (!st || !st->enabled || st->safe_mode_locked || !menu) {
        return 0;
    }
    Grid9Mode mode;
    const Grid9Entry *entry = NULL;
    if (!menu_focused_entry(menu, &mode, &entry)) {
        return 0;
    }
    if (out_title_id) {
        *out_title_id = entry->title_id;
    }
    if (cb && cb->apply_title) {
        cb->apply_title(menu, widget_id, entry->title_id);
    }
    return 1;
}

int grid9_hook_u82_parent_summary(const Grid9State *st, uint32_t prop_id,
                                  uint32_t stock_val, const Grid9Callbacks *cb, uint16_t *out_title_id) {
    uint32_t eff = grid9_hook_u71_prop_read(st, prop_id, stock_val);
    if (eff >= GRID9_COUNT) {
        eff = 0u;
    }
    uint16_t title = k_catalog[eff].title_id;
    if (out_title_id) {
        *out_title_id = title;
    }
    if (cb && cb->apply_summary) {
        cb->apply_summary(prop_id, title);
    }
    return 1;
}

int grid9_ram_activate(Grid9State *st, Grid9Mode mode, uint16_t ctrl_id,
                       const Grid9Callbacks *cb, int *stock_setter_called) {
    if (stock_setter_called) {
        *stock_setter_called = 0;
    }
    if (!st || !st->enabled || st->safe_mode_locked || !st->published) {
        return 0;
    }
    int val = grid9_ctrl_to_value(mode, ctrl_id);
    if (val < 0 || val >= (int)GRID9_COUNT) {
        return 0;
    }
    const Grid9Entry *entry = &k_catalog[val];
    if (mode == GRID9_MODE_PHOTO) {
        st->photo_sel = (uint8_t)val;
        st->dirty_cfg = 1u;
        /* Only stock-native values may optionally sync stock setter; extended values NEVER touch SNOR! */
        if (entry->stock_in_photo && cb && cb->prop_set) {
            cb->prop_set(GRID9_PROP_PHOTO_D16, (uint32_t)val);
            if (stock_setter_called) {
                *stock_setter_called = 1;
            }
        }
    } else {
        st->video_sel = (uint8_t)val;
        st->dirty_cfg = 1u;
        if (entry->stock_in_video && cb && cb->prop_set) {
            cb->prop_set(GRID9_PROP_VIDEO_G17, (uint32_t)val);
            if (stock_setter_called) {
                *stock_setter_called = 1;
            }
        }
    }
    return 1;
}

int grid9_ram_video_populate(const Grid9State *st, Grid9MenuObj *video_menu,
                             const Grid9Callbacks *cb, int *bound_90pct_row_idx) {
    if (bound_90pct_row_idx) {
        *bound_90pct_row_idx = -1;
    }
    if (!st || !video_menu || !cb || video_menu->page_id != GRID9_PAGE_VIDEO) {
        return 0;
    }
    /* Direct RAM replacement for stock 0x40532D18..0x40532E34 (U83 = 0 sites) */
    uint32_t stock_val = cb->prop_get ? cb->prop_get(GRID9_PROP_VIDEO_G17) : 0u;
    uint32_t active_val = grid9_hook_u71_prop_read(st, GRID9_PROP_VIDEO_G17, stock_val);
    if (active_val >= GRID9_COUNT) {
        active_val = 0u;
    }
    uint16_t ctrl_id = grid9_value_to_ctrl(GRID9_MODE_VIDEO, (uint8_t)active_val);

    if (!cb->is_touch_active || cb->is_touch_active() != 1) {
        if (cb->set_focus) {
            cb->set_focus(video_menu, ctrl_id);
        }
    }
    if (cb->set_check) {
        cb->set_check(video_menu, ctrl_id, 1);
    }

    for (uint32_t i = 0; i < GRID9_COUNT; i++) {
        void *row = cb->get_list_row ? cb->get_list_row(video_menu->list_obj, 1u, i) : NULL;
        if (!row) {
            continue;
        }
        if (i == 8u) {
            /* Row 8 is stock value 8 ("90%" dynamic string at 0x42A06E71) */
            if (cb->set_dyn_text) {
                cb->set_dyn_text(GRID9_STR_90PCT_VA, GRID9_DYNAMIC_90_SLOT, GRID9_DYNAMIC_90_STYLE);
            }
            if (cb->bind_row_slot) {
                cb->bind_row_slot(row, 3u, GRID9_DYNAMIC_90_SLOT);
            }
            if (bound_90pct_row_idx) {
                *bound_90pct_row_idx = (int)i;
            }
        }
        if (cb->refresh_row) {
            cb->refresh_row(row, 0u);
        }
    }

    void *preview_widget = cb->find_widget ? cb->find_widget(video_menu, GRID9_PREVIEW_WIDGET_ID) : NULL;
    if (preview_widget && cb->set_widget_attr) {
        cb->set_widget_attr(preview_widget, 0x1000u, 0x22Au);
    }
    grid9_hook_u82_preview(st, video_menu, preview_widget, cb, NULL);
    grid9_hook_u82_title(st, video_menu, GRID9_TITLE_WIDGET_ID, cb, NULL);
    return 1;
}

static size_t append_uint(char *buf, size_t pos, size_t cap, uint32_t v) {
    char tmp[12];
    size_t n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n > 0u && pos + 1u < cap) {
        buf[pos++] = tmp[--n];
    }
    return pos;
}

int grid9_cfg_format(const Grid9State *st, char *buf, size_t cap) {
    if (!st || !buf || cap < 16u) {
        return -1;
    }
    size_t pos = 0;
    pos = append_uint(buf, pos, cap, st->enabled ? 1u : 0u);
    if (pos + 1u >= cap) return -1;
    buf[pos++] = ' ';
    pos = append_uint(buf, pos, cap, st->photo_sel);
    if (pos + 1u >= cap) return -1;
    buf[pos++] = ' ';
    pos = append_uint(buf, pos, cap, st->video_sel);
    if (pos + 3u > cap) return -1;
    buf[pos++] = '\r';
    buf[pos++] = '\n';
    buf[pos] = '\0';
    return (int)pos;
}

static int parse_u32_token(const char *s, size_t len, size_t *idx, uint32_t *out) {
    size_t i = *idx;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) {
        i++;
    }
    if (i >= len || s[i] < '0' || s[i] > '9') {
        return 0;
    }
    uint32_t v = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        if (v > 1000u) {
            return 0;
        }
        v = v * 10u + (uint32_t)(s[i] - '0');
        i++;
    }
    *idx = i;
    *out = v;
    return 1;
}

int grid9_cfg_parse(Grid9State *st, const char *buf, size_t len) {
    if (!st || !buf || len == 0u || len > 64u) {
        return 0;
    }
    size_t idx = 0;
    uint32_t en = 0, ps = 0, vs = 0;
    if (!parse_u32_token(buf, len, &idx, &en)) return 0;
    if (!parse_u32_token(buf, len, &idx, &ps)) return 0;
    if (!parse_u32_token(buf, len, &idx, &vs)) return 0;
    while (idx < len && (buf[idx] == ' ' || buf[idx] == '\t' || buf[idx] == '\r' || buf[idx] == '\n')) {
        idx++;
    }
    if (idx != len) {
        return 0;
    }
    if (en > 1u) return 0;
    if (!(ps < GRID9_COUNT || ps == GRID9_OFF)) return 0;
    if (!(vs < GRID9_COUNT || vs == GRID9_OFF)) return 0;

    st->enabled = (uint8_t)en;
    st->photo_sel = (uint8_t)ps;
    st->video_sel = (uint8_t)vs;
    st->dirty_cfg = 0u;
    return 1;
}
