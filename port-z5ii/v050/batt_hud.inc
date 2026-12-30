// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Bare-metal Z5II C 1.20 +0U LiveView Battery % HUD driver (1 Hz flush_task).
 * Default OFF (UX_BATT_HUD bit 5 = 0). Never touches DU1 MMIO unless explicitly
 * enabled by the user AND DU1 clock bit 1 (0xA02DAC928 & 2u) is active AND
 * live LCD/EVF selector (0x403A099C) is LCD (1) or EVF (4). */
#ifdef Z5_V052
#include "batt_hud.h"

#ifndef Z5_V060
static BattHudState batt_hud;
#endif

/* Clean & Invalidate to PoC (DC CIVAC): never discards dirty Nikon GUI/OSD
 * pixels in the adjacent partial cache lines [0..7] or [76..127]! */
static void batt_hud_dcache_civac(const void *addr, size_t len) {
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void batt_hud_dcache_cvac(const void *addr, size_t len) {
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static bool batt_hud_du1_clock_on(void) {
    return ((*(const volatile uint32_t *)0xa02dac928ull) & BATT_HUD_DU1_CLK_BIT) != 0u &&
           *(const volatile uintptr_t *)0xa02808478ull == BATT_HUD_DU1_MMIO;
}

#ifdef Z5_V060
static struct {
    _Atomic unsigned live,probe,error,page,format,collisions,paints,app;
} lv_diag;
#endif
static bool batt_hud_in_liveview(void) {
    if (!v050_running() || atomic_load(&slim.live) != 1u ||
        atomic_load(W(0x6a8)) != 0u || atomic_load(W(0x6d8)) != 0u ||
        atomic_load(&format_requested) != 0u) return false;
#ifdef Z5_V060
    uintptr_t cur=FN(0x403e6fcc,uintptr_t (*)(void))();
    uintptr_t diff=cur-0xa028f9fc0ull;
    lv_diag.page=(diff%96 || diff/96>0xffff) ? 0xffffu:(unsigned)(diff/96);
    lv_diag.app=*(const volatile uintptr_t *)0xa0338a9b8ull==0xa028342c8ull;
    /* Top page alone can be a transient DISP subpage. Verify the APPLV
     * application and its page family. Never draw on a menu or help page. */
    if (!lv_diag.app || lv_diag.page<1590 || lv_diag.page>1600 ||
        *(const volatile uint32_t *)cur!=((lv_diag.page<<16)|5u)) return false;
    return true;
#else
    if (*(const volatile uintptr_t *)0xa0338a9b8ull != 0xa028342c8ull) return false;
    uintptr_t cur = FN(0x403e6fcc, uintptr_t (*)(void))();
    return cur == 0xa028f9fc0ull + 96u * 1590u;
#endif
}

#ifndef Z5_V060
/* DU1 (0x15484000) drives BOTH LCD (1024x682, dev=1) and EVF (1280x960, dev=4).
 * DU0 (0x15480000) is HDMI and is NEVER probed. */
static bool batt_hud_probe_surface(BattHudSurface *out) {
    if (!batt_hud_du1_clock_on()) return false;
    uint32_t dev = FN(0x403a099c, uint32_t (*)(void))();
    if (dev != 1u && dev != 4u) return false;

    const uintptr_t du = BATT_HUD_DU1_MMIO;
    BattHudMmio r;
    r.osd_on   = *(const volatile uint32_t *)(du + BATT_HUD_OFF_OSD_ON);
    r.en       = *(const volatile uint32_t *)(du + BATT_HUD_OFF_EN);
    r.fmt      = *(const volatile uint32_t *)(du + BATT_HUD_OFF_FMT);
    r.bank_sel = *(const volatile uint32_t *)(du + BATT_HUD_OFF_BANK_SEL);
    r.size     = *(const volatile uint32_t *)(du + BATT_HUD_OFF_SIZE);
    r.ystr     = *(const volatile uint32_t *)(du + BATT_HUD_OFF_YSTR);
    r.astr     = *(const volatile uint32_t *)(du + BATT_HUD_OFF_ASTR);
    r.alp_lo   = *(const volatile uint32_t *)(du + BATT_HUD_OFF_ALP_L);
    r.alp_hi   = *(const volatile uint32_t *)(du + BATT_HUD_OFF_ALP_H);
    unsigned bank = (r.bank_sel >> 16) & 3u;
    for (unsigned b = 0; b < 4u; b++) {
        r.yuv_lo[b] = (b == bank) ? *(const volatile uint32_t *)(du + BATT_HUD_OFF_YUV_BASE + b * 8u) : 0u;
        r.yuv_hi[b] = (b == bank) ? *(const volatile uint32_t *)(du + BATT_HUD_OFF_YUV_BASE + b * 8u + 4u) : 0u;
    }
    return batt_hud_parse_mmio(&r, out);
}

static void batt_hud_wipe(void) {
    if (!batt_hud.mru_count) return;
    BattHudSurface live;
    bool du1_live = batt_hud_probe_surface(&live);
    batt_hud_wipe_mru_checked(&batt_hud, du1_live, du1_live ? &live : NULL,
                              batt_hud_dcache_civac, batt_hud_dcache_cvac);
}

static void batt_hud_tick_1hz(void) {
    if (!(ux_mode() & UX_BATT_HUD) || !batt_hud_in_liveview()) {
        batt_hud_wipe();
        return;
    }
    BattHudSurface surf;
    if (!batt_hud_probe_surface(&surf)) {
        batt_hud_wipe();
        return;
    }

    Z5PowerSnapshotV1 snap;
    Z5External ext;
    bool valid = false, external = false;
    unsigned pct = 0;
    if (z5_power_read_local(&z5_power_cache, &snap, &ext)) {
        if (ext.known && ext.active) {
            external = true;
            valid = true;
        } else if (snap.abi == Z5_POWER_ABI && snap.bytes == sizeof snap &&
                   snap.valid == 1 && snap.battery_status == Z5_BATT_OK &&
                   snap.active_slot < (snap.grip_attached == 1 ? 3u : 1u)) {
            const Z5PowerSlotV1 *sl = &snap.slot[snap.active_slot];
            if (sl->valid == 1 && sl->charge_pct <= 100u) {
                pct = sl->charge_pct;
                valid = true;
            }
        }
    }
    (void)batt_hud_paint_surface(&batt_hud, &surf, pct, external, valid,
                                 batt_hud_dcache_civac, batt_hud_dcache_cvac);
}
#endif
#endif
