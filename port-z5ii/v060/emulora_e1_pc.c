/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "emulora_e1_pc.h"
#ifdef Z5_V060
#include "../z5_atomic.h"
#endif

static void mem_copy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static void mem_zero(void *dst, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = 0u;
}

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint64_t rd_u64(const uint8_t *p) {
    uint64_t v = 0u;
    for (unsigned i = 0; i < 8u; i++) v |= ((uint64_t)p[i]) << (i * 8u);
    return v;
}

static void wr_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_u64(uint8_t *p, uint64_t v) {
    for (unsigned i = 0; i < 8u; i++) p[i] = (uint8_t)((v >> (i * 8u)) & 0xFFu);
}

static bool bytes_equal(const uint8_t *a, const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

bool em_e1_init(EmE1Context *ctx, const uint8_t neutral_params_80[EM_E1_PARAMS_BYTES]) {
    if (!ctx || !neutral_params_80) return false;
    mem_zero(ctx, sizeof(*ctx));
    mem_copy(ctx->neutral_params_80, neutral_params_80, EM_E1_PARAMS_BYTES);
    ctx->neutral_params_loaded = 1u;
    atomic_store_explicit(&ctx->armed, 0u, memory_order_release);
    atomic_store_explicit(&ctx->retired, 0u, memory_order_release);
    atomic_store_explicit(&ctx->gen_counter, 1u, memory_order_release);
    return true;
}

bool em_e1_reorder_photo_053(EmE1Context *ctx, const EmNativeRow44 src[EM_E1_SCENE_053_ROWS]) {
    if (!ctx || !src) return false;
    /* P0 invariant: row 0 = Auto (0x2AD3), row 2 = Neutral (0x29A1), row 13 = Morning (0x2B4F) */
    if (src[0].word[6] != EM_E1_CTRL_PHOTO_AUTO ||
        src[2].word[6] != EM_E1_CTRL_PHOTO_NEUTRAL ||
        src[13].word[6] != EM_E1_CTRL_PHOTO_MORNING) {
        return false;
    }
    /* Copy rows 0..2 unchanged (Auto, Standard, Neutral) */
    for (unsigned i = 0u; i < 3u; i++) ctx->photo_rows[i] = src[i];
    /* Place Morning (Emulora) at index 3, right after Neutral */
    ctx->photo_rows[3] = src[13];
    /* Shift rows 3..12 -> 4..13 */
    for (unsigned i = 3u; i < 13u; i++) ctx->photo_rows[i + 1u] = src[i];
    /* Copy remaining rows 14..52 unchanged */
    for (unsigned i = 14u; i < EM_E1_SCENE_053_ROWS; i++) ctx->photo_rows[i] = src[i];
    return true;
}

bool em_e1_reorder_video_132(EmE1Context *ctx, const EmNativeRow44 src[EM_E1_SCENE_132_ROWS]) {
    if (!ctx || !src) return false;
    /* P0 invariant: row 0 = Same as Photo (0x2D78), row 3 = Neutral (0x2D7A), row 14 = Morning (0x2EFD) */
    if (src[0].word[6] != EM_E1_CTRL_VIDEO_SAME ||
        src[3].word[6] != EM_E1_CTRL_VIDEO_NEUTRAL ||
        src[14].word[6] != EM_E1_CTRL_VIDEO_MORNING) {
        return false;
    }
    for (unsigned i = 0u; i < 4u; i++) ctx->video_rows[i] = src[i];
    ctx->video_rows[4] = src[14];
    for (unsigned i = 4u; i < 14u; i++) ctx->video_rows[i + 1u] = src[i];
    for (unsigned i = 15u; i < EM_E1_SCENE_132_ROWS; i++) ctx->video_rows[i] = src[i];
    return true;
}

bool em_e1_reorder_q(EmE1Context *ctx, EmQEntry16 q_table[EM_E1_Q_COUNT],
                     bool is_video, bool apply_ux_hide) {
    if (!ctx || !q_table) return false;
    const uint32_t base = is_video ? 50u : 0u;
    const uint32_t target_lid = base + EM_E1_LID_MORNING;
    const uint32_t neutral_lid = base + EM_E1_LID_NEUTRAL;

    /* Find Morning & verify Neutral is at index 2 */
    int morning_idx = -1;
    for (unsigned i = 0u; i < EM_E1_Q_COUNT; i++) {
        if (q_table[i].lid == target_lid) {
            morning_idx = (int)i;
            break;
        }
    }
    if (morning_idx < 0 || q_table[2].lid != neutral_lid) return false;

    /* Save canonical backup once before first mutation */
    if (is_video) {
        if (!(ctx->q_backed_up & 2u)) {
            mem_copy(ctx->q_video_backup, q_table, sizeof(ctx->q_video_backup));
            ctx->q_backed_up |= 2u;
        }
    } else {
        if (!(ctx->q_backed_up & 1u)) {
            mem_copy(ctx->q_photo_backup, q_table, sizeof(ctx->q_photo_backup));
            ctx->q_backed_up |= 1u;
        }
    }

    /* Move Morning to index 3 (right after Neutral at index 2) */
    if (morning_idx != 3) {
        EmQEntry16 saved = q_table[morning_idx];
        if (morning_idx > 3) {
            for (int i = morning_idx; i > 3; i--) q_table[i] = q_table[i - 1];
        } else {
            for (int i = morning_idx; i < 3; i++) q_table[i] = q_table[i + 1];
        }
        q_table[3] = saved;
    }

    /* Apply UX_HIDE exemption: hide Creative lid 11..30 EXCEPT lid 0x0C (Morning/Emulora)! */
    if (apply_ux_hide) {
        for (unsigned i = 0u; i < EM_E1_Q_COUNT; i++) {
            uint32_t rel = q_table[i].lid - base;
            if (rel >= 11u && rel <= 30u) {
                if (rel == EM_E1_LID_MORNING) {
                    q_table[i].visible = q_table[i].avail ? 1u : 0u;
                } else {
                    q_table[i].visible = 0u;
                }
            }
        }
    }
    return true;
}

bool em_e1_patch_row3_events(EmEventEntry24 *dst_events, const EmEventEntry24 *src_events,
                             size_t count, uint64_t pre_entry_fn) {
    if (!dst_events || !src_events || count == 0u || !pre_entry_fn) return false;
    bool patched_right = false;
    bool patched_ok = false;
    for (size_t i = 0u; i < count; i++) {
        dst_events[i] = src_events[i];
        uint32_t ev = dst_events[i].ev_id;
        if (ev == EM_E1_EV_RIGHT_KEY || ev == EM_E1_EV_RIGHT_ALT) {
            dst_events[i].fn = pre_entry_fn;
            dst_events[i].dst = EM_E1_PAGE_ZUI_HELLO;
            patched_right = true;
        } else if (ev == EM_E1_EV_OK_KEY || ev == EM_E1_EV_OK_COMMIT) {
            dst_events[i].fn = pre_entry_fn;
            dst_events[i].dst = EM_E1_PAGE_ZUI_HELLO;
            patched_ok = true;
        }
    }
    return patched_right || patched_ok;
}

static void publish_tag(EmE1Context *ctx, uint64_t rec_va, bool is_video) {
#ifdef Z5_V060
    uint32_t g = z5_add(&ctx->gen_counter, 1u);
#else
    uint32_t g = atomic_fetch_add_explicit(&ctx->gen_counter, 1u, memory_order_acq_rel);
#endif
    unsigned slot = g & (EM_E1_TAG_SLOTS - 1u);
    /* Write payload then release-store rec_va so U228 sees consistent (va, gen, is_video) */
    atomic_store_explicit(&ctx->tags[slot].gen, g, memory_order_relaxed);
    atomic_store_explicit(&ctx->tags[slot].is_video, is_video ? 1u : 0u, memory_order_relaxed);
    atomic_store_explicit(&ctx->tags[slot].rec_va, rec_va, memory_order_release);
}

static void clear_stale_tags(EmE1Context *ctx, uint64_t out_rec_va) {
    for (unsigned i = 0u; i < EM_E1_TAG_SLOTS; i++) {
        uint64_t expected = out_rec_va;
#ifdef Z5_V060
        (void)z5_compare64(&ctx->tags[i].rec_va, &expected, 0u);
#else
        atomic_compare_exchange_strong_explicit(
            &ctx->tags[i].rec_va, &expected, 0u,
            memory_order_acq_rel, memory_order_relaxed);
#endif
    }
}

static void inc_u32(_Atomic uint32_t *p) {
#ifdef Z5_V060
    (void)z5_add(p, 1u);
#else
    atomic_fetch_add_explicit(p, 1u, memory_order_relaxed);
#endif
}

bool em_e1_on_u263_pc_rec(EmE1Context *ctx, const uint32_t *out_lid,
                          uint8_t out_rec[EM_E1_PC_REC_BYTES],
                          uint64_t out_rec_va, bool is_video) {
    if (!ctx || !out_lid || !out_rec || !ctx->neutral_params_loaded) return false;
    if (atomic_load_explicit(&ctx->retired, memory_order_acquire) ||
        !atomic_load_explicit(&ctx->armed, memory_order_acquire)) {
        return false;
    }

    uint32_t lid = *out_lid;
    if (lid == EM_E1_LID_NEUTRAL) {
        /* Real Neutral (自然): NEVER rewrite, NEVER tag! Invalidate any stale tag at out_rec_va */
        clear_stale_tags(ctx, out_rec_va);
        inc_u32(&ctx->neutral_passes);
        return false;
    }

    if (lid != EM_E1_LID_MORNING) {
        /* Any other Picture Control: clear any stale tag at out_rec_va and leave untouched */
        clear_stale_tags(ctx, out_rec_va);
        return false;
    }

    /* lid == 0x0C (Morning / Emulora dedicated slot):
     * Rewrite the 0x158-byte output copy in-place to 100% pure Stock Neutral! */
    static const char neutral_name[20] = "NEUTRAL";
    mem_copy(out_rec + EM_E1_PC_OFF_NAME, neutral_name, 20u);
    out_rec[EM_E1_PC_OFF_MODE] = 0u;
    mem_copy(out_rec + EM_E1_PC_OFF_PARAMS0, ctx->neutral_params_80, EM_E1_PARAMS_BYTES);
    mem_copy(out_rec + EM_E1_PC_OFF_PARAMS1, ctx->neutral_params_80, EM_E1_PARAMS_BYTES);
    mem_copy(out_rec + EM_E1_PC_OFF_PARAMS2, ctx->neutral_params_80, EM_E1_PARAMS_BYTES);
    wr_u16(out_rec + EM_E1_PC_OFF_TYPE, (uint16_t)EM_E1_TYPE_NEUTRAL);
    wr_u64(out_rec + EM_E1_PC_OFF_DESC, EM_E1_DESC_NEUTRAL_VA);
    wr_u64(out_rec + EM_E1_PC_OFF_CURVE, 0ULL);
    wr_u32(out_rec + EM_E1_PC_OFF_IS_CLOUD, 0u);
    mem_zero(out_rec + EM_E1_PC_OFF_CLOUD_META, 44u);

    publish_tag(ctx, out_rec_va, is_video);
    if (is_video) {
        inc_u32(&ctx->video_rewrites);
    } else {
        inc_u32(&ctx->still_rewrites);
    }
    return true;
}

bool em_e1_u228_should_apply_2a(EmE1Context *ctx, uint64_t rec_va,
                                const uint8_t rec_bytes[EM_E1_PC_REC_BYTES],
                                bool is_still_mipu) {
    if (!ctx || !rec_va || !rec_bytes || !ctx->neutral_params_loaded) return false;
    if (atomic_load_explicit(&ctx->retired, memory_order_acquire) ||
        !atomic_load_explicit(&ctx->armed, memory_order_acquire)) {
        return false;
    }

    /* Confirm record has pure Neutral baseline (prevent Creative/Custom corruption) */
    if (rd_u16(rec_bytes + EM_E1_PC_OFF_TYPE) != EM_E1_TYPE_NEUTRAL) return false;
    if (rd_u64(rec_bytes + EM_E1_PC_OFF_DESC) != EM_E1_DESC_NEUTRAL_VA) return false;
    if (rd_u64(rec_bytes + EM_E1_PC_OFF_CURVE) != 0ULL) return false;
    if (!bytes_equal(rec_bytes + EM_E1_PC_OFF_PARAMS0, ctx->neutral_params_80, EM_E1_PARAMS_BYTES)) {
        return false;
    }

    /* Must match an active U263 tag for THIS exact record address (excludes real Neutral!) */
    bool tagged = false;
    for (unsigned i = 0u; i < EM_E1_TAG_SLOTS; i++) {
        if (atomic_load_explicit(&ctx->tags[i].rec_va, memory_order_acquire) == rec_va) {
            tagged = true;
            break;
        }
    }
    if (!tagged) return false;

    if (is_still_mipu) {
        inc_u32(&ctx->mipu_still_hits);
    } else {
        inc_u32(&ctx->mipu_lv_hits);
    }
    return true;
}

const char *em_e1_text_override(const EmE1Context *ctx, uint32_t tid, bool zh) {
    if (!ctx || tid != EM_E1_TID_MORNING) return NULL;
    if (atomic_load_explicit(&ctx->retired, memory_order_acquire) ||
        !atomic_load_explicit(&ctx->armed, memory_order_acquire)) {
        return NULL;
    }
    if (!zh) return "Emulora Film";
    if (atomic_load_explicit(&ctx->u137_font_ok, memory_order_acquire)) {
        return "Emulora \xe8\x83\xb6\xe7\x89\x87\xe6\xa8\xa1\xe6\x8b\x9f"; /* Emulora 胶片模拟 */
    }
    /* 100% stock F2 fallback (zero missing glyphs, no tofu box) */
    return "Emulora \xe6\xa8\xa1\xe6\x8b\x9f"; /* Emulora 模拟 */
}

bool em_e1_safe_teardown(EmE1Context *ctx, uint32_t current_page, uint32_t pc_panel_state,
                         EmQEntry16 *q_photo, EmQEntry16 *q_video) {
    if (!ctx) return false;
    if (atomic_load_explicit(&ctx->retired, memory_order_acquire)) return true;

    /* Deferred teardown contract: never mutate active PC scenes or open PC panel */
    if (current_page == EM_E1_PAGE_053 ||
        current_page == 0x0132u ||
        current_page == EM_E1_PAGE_ZUI_HELLO ||
        pc_panel_state == 1u) {
        return false;
    }
    if (current_page != EM_E1_PAGE_ROOT_LV) {
        return false;
    }

    /* Disarm first so U263/U228/m1_text stop intercepting immediately */
    atomic_store_explicit(&ctx->armed, 0u, memory_order_release);
    for (unsigned i = 0u; i < EM_E1_TAG_SLOTS; i++) {
        atomic_store_explicit(&ctx->tags[i].rec_va, 0u, memory_order_release);
    }

    /* Restore canonical Q ordering & visibility */
    if (q_photo && (ctx->q_backed_up & 1u)) {
        mem_copy(q_photo, ctx->q_photo_backup, sizeof(ctx->q_photo_backup));
    }
    if (q_video && (ctx->q_backed_up & 2u)) {
        mem_copy(q_video, ctx->q_video_backup, sizeof(ctx->q_video_backup));
    }
    atomic_store_explicit(&ctx->retired, 1u, memory_order_release);
    return true;
}

bool em_e1_nvm_enum_is_stock_safe(uint32_t nvm_07000526_raw) {
    /* Z5II C 1.20 built-in raw Picture Control enum range:
     * 0x00..0x06 standard/neutral/vivid/mono/portrait/landscape/flat,
     * 0x08..0x1B Creative 1..20 (Morning = 0x09). */
    return (nvm_07000526_raw == EM_E1_RAW_MORNING) ||
           (nvm_07000526_raw == EM_E1_RAW_NEUTRAL) ||
           (nvm_07000526_raw <= 0x1Bu && nvm_07000526_raw != 0x07u);
}
