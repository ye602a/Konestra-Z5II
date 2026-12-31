/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "longexp_z5ii_bridge.h"

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

/* Exact Nikon Z5II C 1.20 0x07000205 shutter LUT for >= 2.0s (raw <= -24).
 * 1/3-stop steps (-8 per 1/3 EV) verified directly from C 1.20 ROM 0x43F8A0D0:
 *   -24 -> 2.0s (20 ds), -32 -> 2.5s (25 ds), -40 -> 3.0s (30 ds),
 *   -48 -> 4.0s (40 ds), -56 -> 5.0s (50 ds), -64 -> 6.0s (60 ds),
 *   -72 -> 8.0s (80 ds), -80 -> 10.0s (100 ds), -88 -> 13.0s (130 ds),
 *   -96 -> 15.0s (150 ds), -104 -> 20.0s (200 ds), -112 -> 25.0s (250 ds),
 *   -120 -> 30.0s (300 ds). */
uint32_t le_z5ii_shutter_raw_to_ds(int32_t raw_07000205) {
    static const uint16_t k_third_stop_ds[13] = {
        20u, 25u, 30u, 40u, 50u, 60u, 80u, 100u, 130u, 150u, 200u, 250u, 300u
    };
    if (raw_07000205 > -24) return 0u; /* Strictly reject < 2.0s */
    if (raw_07000205 <= -120) return 300u;
    uint32_t neg = (uint32_t)(-raw_07000205);
    /* Map 1/3-stop (-8) or 1/2-stop (-12) steps monotonically into [20, 300] ds */
    uint32_t idx = (neg - 24u + 4u) / 8u;
    if (idx > 12u) idx = 12u;
    return (uint32_t)k_third_stop_ds[idx];
}

static bool default_validate_ddr_va(uint64_t va, size_t bytes) {
    if (bytes == 0u || bytes > UINT64_C(0x40000000)) return false;
    return va >= UINT64_C(0xA00000000) && va <= UINT64_C(0xA40000000) - bytes;
}

static bool bridge_va_ok(const LeZ5iiBridge *b, uint64_t va, size_t bytes) {
    if (b->ops.validate_va) {
        return b->ops.validate_va(b->ops.ctx, va, bytes);
    }
    return default_validate_ddr_va(va, bytes);
}

static bool live_safety_ok(const LeZ5iiLiveState *live) {
    if (!live) return false;
    return live->card_present == 1u &&
           live->card_ejecting == 0u &&
           live->standby_or_off == 0u &&
           live->safe_mode == 0u &&
           live->ui_blocked == 0u;
}

static bool live_vg_ok(const LeZ5iiLiveState *live) {
    return live && live->display_on == 1u && live->vg_active == 1u && live->vg_ctx != 0u;
}

static void erase_osd(LeZ5iiBridge *b, const LeZ5iiLiveState *live) {
    if (!b->screen_dirty) return;
    b->clear_pending = 1u;
    if (!live_vg_ok(live) || live->ui_blocked || live->standby_or_off ||
        (live->type2018==LE_Z5II_TYPE_NORMAL && !live->gui_active &&
         live->cap_state!=LE_Z5II_CAP_IDLE)) return;
    /* Never erase a different page, target or a replacement context. */
    if (b->dirty_ctx == live->vg_ctx && b->dirty_surface == live->surface_id) {
        const LeZ5iiClear clear = { .x=LE720_LCD_X0, .y=LE720_LCD_Y0,
                                    .width=LE720_W, .height=LE720_H };
        if (!b->ops.vg_clear || !b->ops.vg_clear(live,&clear)) return;
        b->clears_emitted++;
    }
    b->screen_dirty = b->clear_pending = 0u;
}

static void release_pool0_lock(LeZ5iiBridge *b) {
    if (b->pool0_held) {
        if (b->ops.pool0_release) {
            b->ops.pool0_release(b->ops.ctx);
        }
        b->pool0_held = 0u;
    }
}

static void finish_active_session(LeZ5iiBridge *b, const LeZ5iiLiveState *live,
                                  uint32_t now_ds) {
    if (b->cur_mode != LE720_MODE_NONE && b->cur_mode != LE720_MODE_LENR) {
        uint32_t el_s = (now_ds >= b->cur_start_ds) ? ((now_ds - b->cur_start_ds + 5u) / 10u) : 0u;
        if (b->cur_total_s > 0u) {
            b->last_exp_s = b->cur_total_s;
        } else if (el_s > 0u) {
            b->last_exp_s = (el_s <= 900u) ? el_s : 900u;
        }
    }
    /* The synchronous draw has consumed the A8 plane. A deferred erase
     * retains only target identity, never a Pool 0 lease or pixel pointer. */
    erase_osd(b, live);
    le720_session_abort(&b->session);
    release_pool0_lock(b);
    b->cur_mode = LE720_MODE_NONE;
    b->cur_total_s = 0u;
    b->synth_countdown = 0u;
    b->phase = (uint8_t)LE_BRIDGE_IDLE;
}

int le_z5ii_bridge_init(LeZ5iiBridge *b, const LeZ5iiPlatformOps *ops,
                        Le720ThemeId theme, Le720StyleId style) {
    if (!b || !ops || !ops->pool0_alloc || !ops->pool0_free || !ops->vg_submit || !ops->vg_clear) return 0;
    uint8_t *p = (uint8_t *)b;
    for (size_t i = 0u; i < sizeof(*b); i++) p[i] = 0u;

    b->ops = *ops;
    b->next_serial = 1u;
    b->theme = (theme == LE720_THEME_ASTRONIGHT) ? (uint8_t)LE720_THEME_ASTRONIGHT
                                                 : (uint8_t)LE720_THEME_DARKROOM;
    b->style = (style == LE720_STYLE_QUIET_2C) ? (uint8_t)LE720_STYLE_QUIET_2C
                                               : (uint8_t)LE720_STYLE_VERNIER_2B;
    b->phase = (uint8_t)LE_BRIDGE_IDLE;
    return le720_session_init(&b->session, ops->pool0_alloc, ops->pool0_free, ops->ctx);
}

void le_z5ii_bridge_configure(LeZ5iiBridge *b, bool enabled, Le720ThemeId theme,
                              Le720StyleId style, uint32_t target_s, bool passive_poll) {
    if (!b) return;
    b->enabled = enabled ? 1u : 0u;
    if (theme == LE720_THEME_DARKROOM || theme == LE720_THEME_ASTRONIGHT) {
        b->theme = (uint8_t)theme;
    }
    if (style == LE720_STYLE_VERNIER_2B || style == LE720_STYLE_QUIET_2C) {
        b->style = (uint8_t)style;
    }
    b->target_s = (target_s <= 5999u) ? target_s : 5999u;
    b->passive_poll = passive_poll ? 1u : 0u;
}

bool le_z5ii_on_u65_event(LeZ5iiBridge *b, const uint8_t msg[20],
                          const LeZ5iiLiveState *snap) {
    if (!b || !msg || !snap) return false;
    uint32_t next_tail = (b->ring_tail + 1u) & (LE_Z5II_RING_CAP - 1u);
    if (next_tail == atomic_load_explicit(&b->ring_head,memory_order_acquire)) {
        b->ring_dropped++;
        return false;
    }
    LeZ5iiEventItem *slot = &b->ring[b->ring_tail];
    for (size_t i = 0u; i < 20u; i++) slot->msg[i] = msg[i];
    slot->now_ds = snap->now_ds;
    slot->type2018 = snap->type2018;
    slot->shutter_raw = snap->shutter_raw;
    slot->init20c2 = snap->init20c2;
    slot->left24ce = snap->left24ce;
    slot->lenr_en_0529 = snap->lenr_en_0529;
    slot->cap_state = snap->cap_state;
    atomic_store_explicit(&b->ring_tail,next_tail,memory_order_release);
    return true;
}

static bool classify_start(LeZ5iiBridge *b, bool is_lenr, uint32_t type2018,
                           int32_t shutter_raw, uint32_t init20c2,
                           uint8_t *out_mode, uint32_t *out_total_s,
                           uint8_t *out_synth, uint32_t *out_target_s) {
    *out_mode = LE720_MODE_NONE;
    *out_total_s = 0u;
    *out_synth = 0u;
    *out_target_s = 0u;

    if (is_lenr) {
        *out_mode = LE720_MODE_LENR;
        uint32_t nr_s = (init20c2 >= 2u && init20c2 <= 900u) ? init20c2 : b->last_exp_s;
        if (nr_s > 900u) nr_s = 900u;
        *out_total_s = nr_s;
        return true;
    }

    if (type2018 == LE_Z5II_TYPE_EXTENDED) {
        if (init20c2 >= 4u && init20c2 <= 900u) {
            *out_mode = LE720_MODE_TIMER;
            *out_total_s = init20c2;
            return true;
        }
        b->rejected_short_shots++;
        return false;
    }

    if (type2018 == LE_Z5II_TYPE_BULB) {
        *out_mode = LE720_MODE_BULB;
        *out_target_s = b->target_s;
        return true;
    }

    if (type2018 == LE_Z5II_TYPE_TIME) {
        *out_mode = LE720_MODE_TIME;
        *out_target_s = b->target_s;
        return true;
    }

    if (type2018 == LE_Z5II_TYPE_NORMAL) {
        uint32_t tv_ds = le_z5ii_shutter_raw_to_ds(shutter_raw);
        if (tv_ds < 20u) {
            /* Strictly reject < 2.0s shots (e.g. 1/100s, 1.0s, 1.6s) */
            b->rejected_short_shots++;
            return false;
        }
        uint32_t tv_s = (tv_ds + 5u) / 10u;
        if (tv_s >= 4u) {
            *out_mode = LE720_MODE_TIMER;
            *out_total_s = tv_s;
            *out_synth = 1u; /* Drive Le720Timer countdown cleanly from monotonic now_ds */
        } else {
            /* 2.0s..3.0s normal long exposure -> count-up with exact target marker */
            *out_mode = LE720_MODE_TIME;
            *out_total_s = tv_s;
            *out_target_s = tv_s;
        }
        return true;
    }

    b->rejected_short_shots++;
    return false;
}

static bool start_session(LeZ5iiBridge *b, const LeZ5iiLiveState *live,
                          bool is_lenr, uint32_t now_ds, uint32_t type2018,
                          int32_t shutter_raw, uint32_t init20c2, uint32_t left24ce,
                          Le720CmdList *cmds_out) {
    uint8_t mode = LE720_MODE_NONE;
    uint32_t total_s = 0u;
    uint8_t synth = 0u;
    uint32_t tgt_s = 0u;

    /* 4041867C bypasses the native display for normal timed exposures.
     * A stale LV app/clock alone is not evidence of a lit countdown. */
    if (type2018 == LE_Z5II_TYPE_NORMAL && !is_lenr && !live->gui_active) return false;
    if (!classify_start(b, is_lenr, type2018, shutter_raw, init20c2,
                        &mode, &total_s, &synth, &tgt_s)) {
        return false;
    }

    /* If transitioning directly from exposure to LENR (or new exposure), finish cleanly first */
    if (b->session.timer.active) {
        finish_active_session(b, live, now_ds);
        if (b->clear_pending) return false;
    }

    /* Acquire Pool 0 arbiter mutex with conservative headroom before allocating 403,200 B */
    if (!b->pool0_held) {
        if (b->ops.pool0_try_acquire &&
            !b->ops.pool0_try_acquire(b->ops.ctx, LE_Z5II_P0_MIN_FREE)) {
            b->pool0_denied++;
            return false;
        }
        b->pool0_held = 1u;
    }

    uint32_t serial = b->next_serial++;
    if (serial == 0u) serial = b->next_serial++;

    Le720Exposure ex;
    uint8_t *p = (uint8_t *)&ex;
    for (size_t i = 0u; i < sizeof(ex); i++) p[i] = 0u;

    ex.serial = serial;
    ex.now_ds = now_ds;
    ex.type2018 = (mode == LE720_MODE_TIMER) ? 1u : type2018;
    ex.initial20c2 = total_s;
    ex.left24ce = (mode == LE720_MODE_TIMER)
                    ? ((synth || left24ce == 0u || left24ce > total_s) ? total_s : left24ce)
                    : left24ce;
    ex.target_s = tgt_s;
    ex.event = (uint8_t)LE720_EVT_START;
    ex.mode = mode;
    ex.theme = b->theme;
    ex.visible = 1u;
    ex.style = b->style;
    ex.sub_ms = live ? live->sub_ms : 0u;
    ex.opacity_q8 = 255u;

    int act = le720_session_step(&b->session, &ex, cmds_out);
    if (act != LE720_ACT_DRAW) {
        le720_session_abort(&b->session);
        release_pool0_lock(b);
        return false;
    }

    b->cur_serial = serial;
    b->cur_start_ds = now_ds;
    b->cur_total_s = total_s;
    b->cur_mode = mode;
    b->synth_countdown = synth;
    b->phase = (uint8_t)LE_BRIDGE_ACTIVE;
    return true;
}

static bool dispatch_cmdlist(LeZ5iiBridge *b, const LeZ5iiLiveState *live,
                             const Le720CmdList *cmds) {
    if (!cmds || cmds->count == 0u) return false;
    if (!live_vg_ok(live)) return false;

    /* Clean D-cache to PoC on active VG_A_8 front plane BEFORE submitting to 0x402F3AF4 */
    if (b->session.double_buf && b->ops.dcache_cvac) {
        const uint8_t *front = b->session.double_buf +
                               (size_t)b->session.front_idx * LE720_PLANE_BYTES;
        b->ops.dcache_cvac(front, LE720_PLANE_BYTES);
    }

    for (uint32_t i = 0u; i < cmds->count; i++) {
        const Le720VgCmd *c = &cmds->cmds[i];
        if (c->fmt_idx == 7u && c->pixels_va != 0u) {
            size_t span = (size_t)((c->buf_w + 15u) & ~15u) * (size_t)c->buf_h;
            if (!bridge_va_ok(b, c->pixels_va, span)) {
                return false;
            }
        }
        if (!b->ops.vg_submit(live, c)) return false;
        b->screen_dirty = 1u;
        b->dirty_ctx = live->vg_ctx;
        b->dirty_surface = live->surface_id;
    }

    b->frames_drawn++;
    return true;
}

void le_z5ii_bridge_drain(LeZ5iiBridge *b, const LeZ5iiLiveState *live) {
    if (!b) return;
    atomic_store_explicit(&b->ring_head, atomic_load_explicit(&b->ring_tail,memory_order_acquire),memory_order_release); /* Drop pending queued events */
    /* The synchronous draw has consumed the A8 plane. A deferred erase
     * retains only target identity, never a Pool 0 lease or pixel pointer. */
    erase_osd(b, live);
    le720_session_abort(&b->session);
    release_pool0_lock(b);
    b->cur_mode = LE720_MODE_NONE;
    b->cur_total_s = 0u;
    b->synth_countdown = 0u;
    b->phase = (uint8_t)LE_BRIDGE_DRAINED;
    b->drain_count++;
}

int le_z5ii_bridge_tick(LeZ5iiBridge *b, const LeZ5iiLiveState *live,
                        Le720CmdList *opt_last_cmds) {
    if (!b || !live) return LE720_ACT_HIDDEN;
    Le720CmdList local_cmds;
    Le720CmdList *cmds = opt_last_cmds ? opt_last_cmds : &local_cmds;
    cmds->count = 0u;
    cmds->primary_cmd_idx = 0u;

    /* Hard safety gate: immediate zero-leak drain on card eject, standby, safe mode, menu/playback */
    if (b->clear_pending || !live_safety_ok(live) || !live_vg_ok(live) || !b->enabled ||
        (b->screen_dirty && (live->vg_ctx!=b->dirty_ctx || live->surface_id!=b->dirty_surface)) ||
        (live->type2018 == LE_Z5II_TYPE_NORMAL && !live->gui_active) ||
        live->cap_state == LE_Z5II_CAP_CLOSING || live->cap_state == LE_Z5II_CAP_TEARDOWN) {
        if (b->session.timer.active || b->session.live_bytes != 0u || b->screen_dirty || b->pool0_held) {
            le_z5ii_bridge_drain(b, live);
            return LE720_ACT_ERASE;
        }
        atomic_store_explicit(&b->ring_head, atomic_load_explicit(&b->ring_tail,memory_order_acquire),memory_order_release);
        return LE720_ACT_HIDDEN;
    }

    bool had_draw = false;
    bool had_erase = false;

    /* Do not briefly paint an already completed exposure after the worker
     * was busy. Keep the newest END itself for cleanup, plus any later START. */
    uint32_t tail=atomic_load_explicit(&b->ring_tail,memory_order_acquire);
    uint32_t head=atomic_load_explicit(&b->ring_head,memory_order_relaxed);
    for (uint32_t i=head;i!=tail;i=(i+1u)&(LE_Z5II_RING_CAP-1u)) {
        if (read_u32_le(b->ring[i].msg)>=2u) head=i;
    }
    atomic_store_explicit(&b->ring_head,head,memory_order_release);

    /* Path A: Consume U65 0x40418668 non-consuming event ring */
    while (!b->clear_pending && b->ring_head != atomic_load_explicit(&b->ring_tail,memory_order_acquire)) {
        LeZ5iiEventItem ev = b->ring[b->ring_head];
        atomic_store_explicit(&b->ring_head,(b->ring_head+1u)&(LE_Z5II_RING_CAP-1u),memory_order_release);

        uint32_t kind = read_u32_le(ev.msg);
        bool is_lenr = (ev.msg[0x0Cu] != 0u);

        if (kind == 0u) {
            /* START (Exposure or LENR) */
            if (start_session(b, live, is_lenr, ev.now_ds, ev.type2018,
                              ev.shutter_raw, ev.init20c2, ev.left24ce, cmds)) {
                if (dispatch_cmdlist(b, live, cmds)) had_draw = true;
            }
        } else if (kind == 1u) {
            /* TICK */
            if (b->session.timer.active) {
                Le720Exposure ex;
                uint8_t *p = (uint8_t *)&ex;
                for (size_t i = 0u; i < sizeof(ex); i++) p[i] = 0u;
                ex.serial = b->cur_serial;
                ex.now_ds = ev.now_ds;
                ex.type2018 = (b->cur_mode == LE720_MODE_TIMER) ? 1u : ev.type2018;
                ex.initial20c2 = b->cur_total_s;
                ex.left24ce = ev.left24ce;
                ex.target_s = b->session.timer.target_s;
                ex.event = (uint8_t)LE720_EVT_SAMPLE;
                ex.mode = b->cur_mode;
                ex.theme = b->theme;
                ex.visible = 1u;
                ex.style = b->style;
                ex.sub_ms = live->sub_ms;
                ex.opacity_q8 = 255u;

                int act = le720_session_step(&b->session, &ex, cmds);
                if (act == LE720_ACT_DRAW) {
                    if (dispatch_cmdlist(b, live, cmds)) had_draw = true;
                } else {
                    finish_active_session(b, live, ev.now_ds);
                    had_erase = true;
                }
            }
        } else {
            /* END / CANCEL (kind == 2 or unknown) */
            if (b->session.timer.active || b->screen_dirty || b->pool0_held) {
                finish_active_session(b, live, ev.now_ds);
                had_erase = true;
            }
        }
    }

    if (b->clear_pending) return LE720_ACT_HIDDEN;
    /* Path B: +0U passive polling mode (auto-start/stop from CaptureService & GUI latch) */
    if (b->passive_poll) {
        bool cap_open = (live->cap_state == LE_Z5II_CAP_BULB_OPEN ||
                         live->cap_state == LE_Z5II_CAP_TIMED_A ||
                         live->cap_state == LE_Z5II_CAP_TIMED_B);
        bool hw_active = cap_open || (live->gui_active == 1u);
        if (!b->session.timer.active && hw_active) {
            bool is_lenr = (live->gui_active == 1u && !cap_open && live->lenr_en_0529 == 1u && b->last_exp_s > 0u);
            if (start_session(b, live, is_lenr, live->now_ds, live->type2018,
                              live->shutter_raw, live->init20c2, live->left24ce, cmds)) {
                if (dispatch_cmdlist(b, live, cmds)) had_draw = true;
            }
        } else if (b->session.timer.active && !hw_active) {
            finish_active_session(b, live, live->now_ds);
            return LE720_ACT_ERASE;
        }
    }

    /* Smooth 10/30/60 Hz live tick while active */
    if (b->session.timer.active && !had_draw) {
        uint32_t left_s = live->left24ce;
        if (b->cur_mode == LE720_MODE_TIMER && b->synth_countdown) {
            uint32_t el_ds = (live->now_ds >= b->cur_start_ds) ? (live->now_ds - b->cur_start_ds) : 0u;
            uint32_t tot_ds = b->cur_total_s * 10u;
            if (el_ds >= tot_ds) {
                finish_active_session(b, live, live->now_ds);
                return LE720_ACT_ERASE;
            }
            left_s = (tot_ds - el_ds + 9u) / 10u;
        } else if (b->cur_mode == LE720_MODE_TIMER && left_s == 0u) {
            finish_active_session(b, live, live->now_ds);
            return LE720_ACT_ERASE;
        }

        Le720Exposure ex;
        uint8_t *p = (uint8_t *)&ex;
        for (size_t i = 0u; i < sizeof(ex); i++) p[i] = 0u;
        ex.serial = b->cur_serial;
        ex.now_ds = live->now_ds;
        ex.type2018 = (b->cur_mode == LE720_MODE_TIMER) ? 1u : live->type2018;
        ex.initial20c2 = b->cur_total_s;
        ex.left24ce = left_s;
        ex.target_s = b->session.timer.target_s;
        ex.event = (uint8_t)LE720_EVT_SAMPLE;
        ex.mode = b->cur_mode;
        ex.theme = b->theme;
        ex.visible = 1u;
        ex.style = b->style;
        ex.sub_ms = live->sub_ms;
        ex.opacity_q8 = 255u;

        int act = le720_session_step(&b->session, &ex, cmds);
        if (act == LE720_ACT_DRAW) {
            if (dispatch_cmdlist(b, live, cmds)) had_draw = true;
        } else {
            finish_active_session(b, live, live->now_ds);
            had_erase = true;
        }
    }

    if (had_draw) return LE720_ACT_DRAW;
    if (had_erase) return LE720_ACT_ERASE;
    return LE720_ACT_HIDDEN;
}
