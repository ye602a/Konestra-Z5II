/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "vf_focal_hud.h"

static size_t append_u32(char *dst, size_t pos, size_t cap, uint32_t v) {
    char rev[10];
    size_t n = 0u;
    if (v == 0u) {
        rev[n++] = '0';
    } else {
        while (v > 0u && n < sizeof(rev)) {
            rev[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0u && pos + 1u < cap) {
        dst[pos++] = rev[--n];
    }
    if (pos < cap) dst[pos] = '\0';
    return pos;
}

static size_t append_str(char *dst, size_t pos, size_t cap, const char *src) {
    while (src && *src && pos + 1u < cap) {
        dst[pos++] = *src++;
    }
    if (pos < cap) dst[pos] = '\0';
    return pos;
}

static uint32_t clamp_dm(uint32_t dm) {
    if (dm < VF_FOCAL_DM_MIN) return 0u;
    if (dm > VF_FOCAL_DM_MAX) return VF_FOCAL_DM_MAX;
    return dm;
}

/* Format focal length matching Nikon 0x4042C934 & community <1000mm tenths rule:
 *   - >= 1000.0 mm (10000 dm): integer truncation ("1043mm") -> prevents overflow
 *   - <  1000.0 mm with tenths: "%u.%umm" ("24.5mm")
 *   - <  1000.0 mm integer:     "%umm" ("50mm") */
static void format_primary_focal(char out[10], uint32_t dm, bool valid) {
    size_t p = 0u;
    out[0] = '\0';
    if (!valid || dm < VF_FOCAL_DM_MIN) {
        (void)append_str(out, 0u, 10u, "--mm");
        return;
    }
    if (dm > VF_FOCAL_DM_MAX) dm = VF_FOCAL_DM_MAX;
    uint32_t whole = dm / 10u;
    uint32_t frac = dm % 10u;
    p = append_u32(out, p, 10u, whole);
    if (dm < 10000u && frac != 0u) {
        p = append_str(out, p, 10u, ".");
        p = append_u32(out, p, 10u, frac);
    }
    (void)append_str(out, p, 10u, "mm");
}

static void format_zoom_subline(char out[14], bool is_ftz, uint32_t min_dm, uint32_t max_dm) {
    size_t p = 0u;
    out[0] = '\0';
    if (is_ftz) {
        p = append_str(out, p, 14u, "FTZ ");
    }
    uint32_t min_mm = (min_dm + 5u) / 10u;
    uint32_t max_mm = (max_dm + 5u) / 10u;
    p = append_u32(out, p, 14u, min_mm);
    p = append_str(out, p, 14u, "-");
    (void)append_u32(out, p, 14u, max_mm);
}

void vf_focal_resolve(const VfLensRaw *raw, VfFocalResolved *out) {
    if (!out) return;
    out->status = VF_LENS_DETACHED;
    out->focal_dm = 0u;
    out->min_dm = 0u;
    out->max_dm = 0u;
    out->noncpu_num = 0u;
    out->valid = 0u;
    out->primary[0] = '\0';
    out->subline[0] = '\0';

    if (!raw) {
        format_primary_focal(out->primary, 0u, false);
        (void)append_str(out->subline, 0u, sizeof(out->subline), "NO LENS");
        return;
    }

    if (raw->lens_kind_2c0c == 1u || raw->lens_kind_2c0c == 3u) {
        bool is_ftz = (raw->lens_kind_2c0c == 3u);
        uint32_t cur = clamp_dm(raw->focal_cur_dm_2c01);
        uint32_t mn = clamp_dm(raw->focal_min_dm_2c07);
        uint32_t mx = clamp_dm(raw->focal_max_dm_2c08);
        if (cur == 0u) {
            out->status = VF_LENS_DETACHED;
            format_primary_focal(out->primary, 0u, false);
            (void)append_str(out->subline, 0u, sizeof(out->subline), is_ftz ? "FTZ --" : "NO LENS");
            return;
        }
        bool is_zoom = (mn > 0u && mx > mn);
        out->focal_dm = cur;
        out->min_dm = mn;
        out->max_dm = mx;
        out->valid = 1u;
        if (is_zoom) {
            out->status = is_ftz ? VF_LENS_FTZ_ZOOM : VF_LENS_Z_ZOOM;
            format_zoom_subline(out->subline, is_ftz, mn, mx);
        } else {
            out->status = is_ftz ? VF_LENS_FTZ_PRIME : VF_LENS_Z_PRIME;
            (void)append_str(out->subline, 0u, sizeof(out->subline), is_ftz ? "FTZ" : "Z PRIME");
        }
        format_primary_focal(out->primary, cur, true);
        return;
    }

    if (raw->lens_kind_2c0c == 2u) {
        uint32_t slot = raw->noncpu_slot_1b33;
        uint32_t fl = (slot < VF_FOCAL_NONCPU_SLOTS) ? clamp_dm(raw->noncpu_fl_dm) : 0u;
        if (fl > 0u) {
            out->status = VF_LENS_NONCPU_REG;
            out->focal_dm = fl;
            out->min_dm = fl;
            out->max_dm = fl;
            out->noncpu_num = (uint8_t)(slot + 1u);
            out->valid = 1u;
            format_primary_focal(out->primary, fl, true);
            size_t p = append_str(out->subline, 0u, sizeof(out->subline), "MF #");
            (void)append_u32(out->subline, p, sizeof(out->subline), (uint32_t)out->noncpu_num);
        } else {
            out->status = VF_LENS_NONCPU_UNREG;
            format_primary_focal(out->primary, 0u, false);
            (void)append_str(out->subline, 0u, sizeof(out->subline), "MF");
        }
        return;
    }

    /* Detached (kind == 0) or unknown kind (> 3): never fabricate focal length */
    out->status = VF_LENS_DETACHED;
    format_primary_focal(out->primary, 0u, false);
    (void)append_str(out->subline, 0u, sizeof(out->subline), "NO LENS");
}

/* Crisp 5x7 bitmap font covering digits, '.', '-', '#', ' ', 'm', and uppercase labels */
static uint8_t focal_glyph_row(char ch, uint32_t row) {
    static const uint8_t digits[10][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
        {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, /* 2 */
        {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}, /* 3 */
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
        {0x0E,0x10,0x1E,0x11,0x11,0x11,0x0E}, /* 6 */
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
    };
    static const uint8_t g_m[7]    = {0x00,0x00,0x1A,0x15,0x15,0x15,0x15}; /* lowercase m */
    static const uint8_t g_dot[7]  = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}; /* . */
    static const uint8_t g_dash[7] = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}; /* - */
    static const uint8_t g_hash[7] = {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}; /* # */
    static const uint8_t g_E[7]    = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F};
    static const uint8_t g_F[7]    = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10};
    static const uint8_t g_I[7]    = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E};
    static const uint8_t g_L[7]    = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F};
    static const uint8_t g_M[7]    = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11};
    static const uint8_t g_N[7]    = {0x11,0x19,0x15,0x13,0x11,0x11,0x11};
    static const uint8_t g_O[7]    = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E};
    static const uint8_t g_P[7]    = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10};
    static const uint8_t g_R[7]    = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11};
    static const uint8_t g_S[7]    = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E};
    static const uint8_t g_T[7]    = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04};
    static const uint8_t g_Z[7]    = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F};

    if (row >= 7u) return 0u;
    if (ch >= '0' && ch <= '9') return digits[ch - '0'][row];
    switch (ch) {
        case 'm': return g_m[row];
        case '.': return g_dot[row];
        case '-': return g_dash[row];
        case '#': return g_hash[row];
        case 'E': return g_E[row];
        case 'F': return g_F[row];
        case 'I': return g_I[row];
        case 'L': return g_L[row];
        case 'M': return g_M[row];
        case 'N': return g_N[row];
        case 'O': return g_O[row];
        case 'P': return g_P[row];
        case 'R': return g_R[row];
        case 'S': return g_S[row];
        case 'T': return g_T[row];
        case 'Z': return g_Z[row];
        default:  return 0u;
    }
}

static size_t cstr_len(const char *s, size_t max_len) {
    size_t n = 0u;
    while (s && n < max_len && s[n] != '\0') n++;
    return n;
}

static void focal_mru_record(VfFocalHudState *st, const VfDu1Surface *s) {
    for (uint32_t i = 0u; i < st->mru_count; i++) {
        if (st->mru[i].alpha == s->alpha && st->mru[i].yuv == s->yuv &&
            vf_du1_surface_same_geom(&st->mru[i], s)) {
            VfDu1Surface cur = st->mru[i];
            for (uint32_t j = i; j > 0u; j--) st->mru[j] = st->mru[j - 1u];
            st->mru[0] = cur;
            return;
        }
    }
    uint32_t limit = (st->mru_count < VF_DU1_MRU_SLOTS) ? st->mru_count : (VF_DU1_MRU_SLOTS - 1u);
    for (uint32_t j = limit; j > 0u; j--) st->mru[j] = st->mru[j - 1u];
    st->mru[0] = *s;
    if (st->mru_count < VF_DU1_MRU_SLOTS) st->mru_count++;
}

bool vf_focal_hud_paint_surface(VfFocalHudState *st, const VfDu1Surface *s,
                                const VfFocalResolved *res,
                                VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    if (!st || !res || !vf_du1_surface_valid(s)) return false;
    if (s->width < VF_FOCAL_HUD_X + VF_FOCAL_HUD_W ||
        s->height < VF_FOCAL_HUD_Y + VF_FOCAL_HUD_H) {
        return false;
    }

    /* Step 1: DC CIVAC alpha rect and enforce foreign-alpha occupancy guard.
     * Rejects Nikon OSD and batt_hud (0xE8..0xEB); tolerates our own focal (0xEC..0xEF)
     * and guide (0xE4..0xE7) sentinels so toggling Focal ON over 4:3 guides succeeds. */
    for (uint32_t dy = 0u; dy < VF_FOCAL_HUD_H; dy++) {
        const uint8_t *arow = s->alpha + (size_t)(VF_FOCAL_HUD_Y + dy) * s->alpha_stride + VF_FOCAL_HUD_X;
        if (dcache_civac) dcache_civac(arow, VF_FOCAL_HUD_W);
        for (uint32_t dx = 0u; dx < VF_FOCAL_HUD_W; dx++) {
            uint8_t a = arow[dx];
            if (a != 0u && !vf_alpha_is_focal(a) && !vf_alpha_is_guide(a)) {
                st->collisions++;
                return false;
            }
        }
    }

    size_t plen = cstr_len(res->primary, sizeof(res->primary) - 1u);
    size_t slen = cstr_len(res->subline, sizeof(res->subline) - 1u);

    /* Primary text: 2x scaled (10x14 px per glyph, 11px pitch -> fits "999.5mm" = 76px) */
    uint32_t pri_w = plen ? (uint32_t)(plen * 11u - 1u) : 0u;
    uint32_t pri_x0 = (pri_w < VF_FOCAL_HUD_W) ? (VF_FOCAL_HUD_W - pri_w) / 2u : 0u;
    const uint32_t pri_y0 = 5u;

    /* Subline text: 1x crisp (5x7 px per glyph, 6px pitch -> fits "FTZ 70-200" = 59px) */
    uint32_t sub_w = slen ? (uint32_t)(slen * 6u - 1u) : 0u;
    uint32_t sub_x0 = (sub_w < VF_FOCAL_HUD_W) ? (VF_FOCAL_HUD_W - sub_w) / 2u : 0u;
    const uint32_t sub_y0 = 24u;

    /* BT.601 limited-range darkroom palette harmonized with batt_hud */
    uint8_t fg_y = res->valid ? 235u : 148u;
    uint8_t fg_u = 128u;
    uint8_t fg_v = 128u;

    /* Subline accent: warm amber-silver for Z/zoom, cool cyan-silver for FTZ, warm amber for MF */
    uint8_t sub_y = 184u, sub_u = 128u, sub_v = 128u;
    if (res->status == VF_LENS_FTZ_PRIME || res->status == VF_LENS_FTZ_ZOOM) {
        sub_y = 192u; sub_u = 148u; sub_v = 108u;
    } else if (res->status == VF_LENS_NONCPU_REG) {
        sub_y = 196u; sub_u = 94u; sub_v = 154u;
    } else if (!res->valid) {
        sub_y = 128u; sub_u = 128u; sub_v = 128u;
    }

    for (uint32_t dy = 0u; dy < VF_FOCAL_HUD_H; dy++) {
        uint8_t *arow = s->alpha + (size_t)(VF_FOCAL_HUD_Y + dy) * s->alpha_stride + VF_FOCAL_HUD_X;
        uint8_t *yrow = s->yuv + (size_t)(VF_FOCAL_HUD_Y + dy) * s->yuv_stride + (size_t)VF_FOCAL_HUD_X * 2u;
        if (dcache_civac) dcache_civac(yrow, VF_FOCAL_HUD_W * 2u);

        for (uint32_t dx = 0u; dx < VF_FOCAL_HUD_W; dx += 2u) {
            uint8_t yv[2] = {18u, 18u};
            uint8_t av[2] = {VF_ALPHA_FOCAL_BG, VF_ALPHA_FOCAL_BG};
            uint8_t pair_u = 128u, pair_v = 128u;

            for (uint32_t sub = 0u; sub < 2u; sub++) {
                uint32_t px = dx + sub;
                bool corner = ((px == 0u || px == VF_FOCAL_HUD_W - 1u) &&
                               (dy == 0u || dy == VF_FOCAL_HUD_H - 1u));
                if (corner) {
                    yv[sub] = 0u;
                    av[sub] = 0u;
                    continue;
                }
                bool border = (px == 0u || px == VF_FOCAL_HUD_W - 1u ||
                               dy == 0u || dy == VF_FOCAL_HUD_H - 1u);
                if (border) {
                    yv[sub] = 96u;
                    av[sub] = VF_ALPHA_FOCAL_BD;
                    continue;
                }
                if (dy >= pri_y0 && dy < pri_y0 + 14u && px >= pri_x0 && px < pri_x0 + pri_w) {
                    uint32_t rel_x = px - pri_x0;
                    uint32_t ci = rel_x / 11u;
                    uint32_t col = rel_x % 11u;
                    if (ci < plen && col < 10u) {
                        uint8_t bits = focal_glyph_row(res->primary[ci], (dy - pri_y0) / 2u);
                        if ((bits >> (4u - (col / 2u))) & 1u) {
                            yv[sub] = fg_y;
                            av[sub] = VF_ALPHA_FOCAL_FG;
                            pair_u = fg_u;
                            pair_v = fg_v;
                        }
                    }
                } else if (dy >= sub_y0 && dy < sub_y0 + 7u && px >= sub_x0 && px < sub_x0 + sub_w) {
                    uint32_t rel_x = px - sub_x0;
                    uint32_t ci = rel_x / 6u;
                    uint32_t col = rel_x % 6u;
                    if (ci < slen && col < 5u) {
                        uint8_t bits = focal_glyph_row(res->subline[ci], dy - sub_y0);
                        if ((bits >> (4u - col)) & 1u) {
                            yv[sub] = sub_y;
                            av[sub] = VF_ALPHA_FOCAL_SUB;
                            pair_u = sub_u;
                            pair_v = sub_v;
                        }
                    }
                }
            }

            arow[dx]      = av[0];
            arow[dx + 1u] = av[1];
            yrow[dx * 2u]      = yv[0];
            yrow[dx * 2u + 2u] = pair_u;
            yrow[dx * 2u + 1u] = yv[1];
            yrow[dx * 2u + 3u] = pair_v;
        }

        if (dcache_cvac) {
            dcache_cvac(arow, VF_FOCAL_HUD_W);
            dcache_cvac(yrow, VF_FOCAL_HUD_W * 2u);
        }
    }

    focal_mru_record(st, s);
    st->paints++;
    st->drawn = 1u;
    return true;
}

void vf_focal_hud_wipe_mru_checked(VfFocalHudState *st, bool du1_active,
                                   const VfDu1Surface *live_ref,
                                   VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    if (!st || st->mru_count == 0u) return;
    if (!du1_active || !vf_du1_surface_valid(live_ref)) {
        st->stale_skips += st->mru_count;
        st->mru_count = 0u;
        st->drawn = 0u;
        st->wipes++;
        return;
    }

    for (uint32_t i = 0u; i < st->mru_count; i++) {
        const VfDu1Surface *s = &st->mru[i];
        if (!vf_du1_surface_valid(s) || !vf_du1_surface_same_geom(s, live_ref) ||
            s->width < VF_FOCAL_HUD_X + VF_FOCAL_HUD_W ||
            s->height < VF_FOCAL_HUD_Y + VF_FOCAL_HUD_H) {
            st->stale_skips++;
            continue;
        }
        for (uint32_t dy = 0u; dy < VF_FOCAL_HUD_H; dy++) {
            uint8_t *arow = s->alpha + (size_t)(VF_FOCAL_HUD_Y + dy) * s->alpha_stride + VF_FOCAL_HUD_X;
            uint8_t *yrow = s->yuv + (size_t)(VF_FOCAL_HUD_Y + dy) * s->yuv_stride + (size_t)VF_FOCAL_HUD_X * 2u;
            if (dcache_civac) {
                dcache_civac(arow, VF_FOCAL_HUD_W);
                dcache_civac(yrow, VF_FOCAL_HUD_W * 2u);
            }
            bool touched = false;
            for (uint32_t dx = 0u; dx < VF_FOCAL_HUD_W; dx += 2u) {
                bool s0 = vf_alpha_is_focal(arow[dx]);
                bool s1 = vf_alpha_is_focal(arow[dx + 1u]);
                if (s0) {
                    arow[dx] = 0u;
                    yrow[dx * 2u] = 0u;
                    touched = true;
                }
                if (s1) {
                    arow[dx + 1u] = 0u;
                    yrow[dx * 2u + 1u] = 0u;
                    touched = true;
                }
                if (s0 && s1) {
                    yrow[dx * 2u + 2u] = 128u;
                    yrow[dx * 2u + 3u] = 128u;
                }
            }
            if (touched && dcache_cvac) {
                dcache_cvac(arow, VF_FOCAL_HUD_W);
                dcache_cvac(yrow, VF_FOCAL_HUD_W * 2u);
            }
        }
    }

    st->mru_count = 0u;
    st->drawn = 0u;
    st->wipes++;
}
